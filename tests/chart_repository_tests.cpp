#include "../src/repositories/ChartRepository.h"
#include "../src/repositories/ChartRepositoryInternal.h"
#include "../src/ScratchlessGameplayPolicy.h"
#include "../src/LongNoteModeUtils.h"
#include "../src/repositories/ChartStorageIdentity.h"
#include "../src/repositories/ScoreCacheQueries.h"
#include "../src/repositories/ScoreRepository.h"
#include "../src/repositories/SqliteRAII.h"
#include "../src/targets.h"
#include "RepositorySqliteTestSupport.h"
#include "support/AllocationFailure.h"
#include "music_select/MusicSelectRepositoryProjection.h"
#include "music_select/MusicSelectAssignmentFolders.h"
#include "music_select/MusicSelectPropertyProjection.h"
#include "music_select/MusicSelectPhysicalDirectory.h"
#include "music_select/MusicSelectPagedSongs.h"
#include "music_select/MusicSelectReplaySlots.h"
#include "music_select/MusicSelectSqlSongs.h"

#include <array>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <tuple>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {

constexpr int kExpectedChartSchemaVersion = 19;

static_assert(std::is_move_constructible_v<ChartRepository::Session>);
static_assert(std::is_move_assignable_v<ChartRepository::Session>);
static_assert(!std::is_copy_constructible_v<ChartRepository::Session>);
static_assert(!std::is_copy_assignable_v<ChartRepository::Session>);
static_assert(std::is_move_constructible_v<ChartRepository::Session::ScanBatch>);
static_assert(std::is_move_assignable_v<ChartRepository::Session::ScanBatch>);
static_assert(
    !std::is_copy_constructible_v<ChartRepository::Session::ScanBatch>);
static_assert(!std::is_copy_assignable_v<ChartRepository::Session::ScanBatch>);

class TempDirectory {
public:
  TempDirectory() {
    static std::atomic<unsigned long long> sequence{0};
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("asobmashow-chart-repository-" + std::to_string(nonce) + "-" +
             std::to_string(sequence.fetch_add(1)));
    std::filesystem::create_directories(path_);
  }

  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

using Database = repository_test::Database;

Database openDatabase(const std::filesystem::path &path) {
  std::filesystem::create_directories(path.parent_path());
  std::string error;
  return repository_test::openDatabase(path, error);
}

bool execute(sqlite3 *database, const std::string &sql) {
  return !executeSqlite(database, sql.c_str()).has_value();
}

int queryInt(sqlite3 *database, const char *sql) {
  SqliteStatementHandle statement;
  assert(prepareSqliteStatement(database, sql, statement) == SQLITE_OK);
  assert(sqlite3_step(statement.get()) == SQLITE_ROW);
  return sqlite3_column_int(statement.get(), 0);
}

std::string queryString(sqlite3 *database, const char *sql) {
  SqliteStatementHandle statement;
  assert(prepareSqliteStatement(database, sql, statement) == SQLITE_OK);
  assert(sqlite3_step(statement.get()) == SQLITE_ROW);
  return sqliteColumnString(statement.get(), 0);
}

void seedChartScore(const std::filesystem::path &path,
                    std::string_view chartPath, std::string_view chartMd5,
                    std::string_view chartSha256, int longNoteMode,
                    int clearRank, int score, int maxScore = 1000) {
  Database database = openDatabase(path);
  assert(database);
  assert(execute(
      database.get(),
      "INSERT INTO scores (chart_path,chart_md5,chart_sha256,ln_mode,"
      "chart_title,chart_artist,score,max_score,max_combo,"
      "combo_break,pgreat,great,good,bad,poor,kpoor,fast,slow,"
      "final_gauge,clear_type) VALUES ('" +
          std::string(chartPath) + "','" + std::string(chartMd5) + "','" +
          std::string(chartSha256) + "'," + std::to_string(longNoteMode) +
          ",'Chart','Artist'," + std::to_string(score) +
          "," + std::to_string(maxScore) + ",50,1,10,9,8,7,6,5,4,3,0.75," +
          std::to_string(clearRank) + ")"));
}

std::atomic<int> *connectionCount = nullptr;
struct ScanBatchSqlObservation {
  std::atomic<int> chartMetaInsertPrepares{0};
  std::atomic<int> begins{0};
  std::atomic<int> commits{0};
  std::mutex mutex;
  std::vector<std::string> chartMetaInsertExecutions;
};
ScanBatchSqlObservation *scanBatchSqlObservation = nullptr;
std::atomic<int> chartMetadataReleasesToDeny{0};
std::mutex traceMutex;
std::vector<std::string> tracedStatements;
std::stop_source *readCancellation = nullptr;
std::string cancelReadSql;
int cancelReadAfterRows = 0;
int observedReadRows = 0;
int observedReadVmSteps = 0;
int observedProbeVmSteps = 0;
std::string deniedChartReadColumn;
std::string deniedDeleteTable;
ChartRepository *observeRevisionAtCommit = nullptr;
std::uint64_t revisionAtCommit = 0;
bool interruptSelectionRead = false;
sqlite3 *labelRefreshWriter = nullptr;
struct PhysicalDirectoryPageObservation {
  std::size_t limit = 0;
  std::size_t offset = 0;
  std::size_t rows = 0;
};
std::vector<PhysicalDirectoryPageObservation> physicalDirectoryPages;

struct FolderStatisticsSqlObservation {
  int statements = 0;
  int rows = 0;
  int richRows = 0;
  int maximumColumns = 0;
  int sorts = 0;
};
FolderStatisticsSqlObservation *folderStatisticsSqlObservation = nullptr;

int scopedScanFullSteps = 0, scopedScanVmSteps = 0;
bool observingScopedScan = false;

int traceStatement(unsigned mask, void *, void *statement, void *) {
  if (statement == nullptr) {
    return 0;
  }
  const char *sql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  const std::string_view sqlText = sql != nullptr ? sql : "";
  if (observeRevisionAtCommit && mask == SQLITE_TRACE_STMT &&
      sqlText.starts_with("COMMIT")) {
    revisionAtCommit = observeRevisionAtCommit->GetLibraryRevision();
  }
  if (labelRefreshWriter && mask == SQLITE_TRACE_ROW &&
      sqlText.starts_with("WITH label_keys(")) {
    assert(sqlite3_exec(labelRefreshWriter,
                        "UPDATE difficulty_tables SET symbol='N' WHERE id=1",
                        nullptr, nullptr, nullptr) == SQLITE_OK);
    labelRefreshWriter = nullptr;
  }
  if (observingScopedScan && mask == SQLITE_TRACE_PROFILE &&
      sqlText.find(" FROM chart_meta") != std::string_view::npos) {
    scopedScanFullSteps += sqlite3_stmt_status(static_cast<sqlite3_stmt *>(statement), SQLITE_STMTSTATUS_FULLSCAN_STEP, 1);
    scopedScanVmSteps += sqlite3_stmt_status(static_cast<sqlite3_stmt *>(statement), SQLITE_STMTSTATUS_VM_STEP, 1);
  }
  if (folderStatisticsSqlObservation != nullptr &&
      sqlText.find("FROM chart_meta cm") != std::string_view::npos) {
    auto &observation = *folderStatisticsSqlObservation;
    if (mask == SQLITE_TRACE_STMT) ++observation.statements;
    if (mask == SQLITE_TRACE_ROW) {
      const int columns = sqlite3_column_count(static_cast<sqlite3_stmt *>(statement));
      ++observation.rows;
      if (columns >= 29) ++observation.richRows;
      observation.maximumColumns = std::max(observation.maximumColumns, columns);
    }
    if (mask == SQLITE_TRACE_PROFILE) {
      observation.sorts += sqlite3_stmt_status(static_cast<sqlite3_stmt *>(statement),
                                               SQLITE_STMTSTATUS_SORT, 0);
    }
  }
  if (sqlText.find("LIMIT @selector_limit OFFSET @selector_offset") !=
      std::string_view::npos) {
    std::lock_guard lock(traceMutex);
    if (mask == SQLITE_TRACE_STMT) {
      char *expanded = sqlite3_expanded_sql(static_cast<sqlite3_stmt *>(statement));
      assert(expanded != nullptr);
      const std::string text(expanded);
      sqlite3_free(expanded);
      const auto limitPosition = text.rfind(" LIMIT ");
      const auto offsetPosition = text.rfind(" OFFSET ");
      assert(limitPosition != std::string::npos && offsetPosition != std::string::npos);
      physicalDirectoryPages.push_back({
          std::stoull(text.substr(limitPosition + 7)),
          std::stoull(text.substr(offsetPosition + 8)), 0});
    } else if (mask == SQLITE_TRACE_ROW) {
      assert(!physicalDirectoryPages.empty());
      ++physicalDirectoryPages.back().rows;
    }
  }
  if (interruptSelectionRead && mask == SQLITE_TRACE_STMT &&
      sqlText.find("@recursive_folder") != std::string_view::npos) {
    sqlite3_interrupt(sqlite3_db_handle(static_cast<sqlite3_stmt *>(statement)));
  }
  if (mask == SQLITE_TRACE_PROFILE) {
    const int steps = sqlite3_stmt_status(static_cast<sqlite3_stmt *>(statement),
                                          SQLITE_STMTSTATUS_VM_STEP, 0);
    if (sqlText.starts_with("SELECT 1 FROM chart_meta cm")) {
      observedProbeVmSteps = steps;
    }
    if (!cancelReadSql.empty() && sqlText.find(cancelReadSql) != std::string::npos) {
      observedReadVmSteps = steps;
    }
    return 0;
  }
  if (readCancellation && sqlText.find(cancelReadSql) != std::string::npos) {
    if (mask == SQLITE_TRACE_ROW) ++observedReadRows;
    if ((mask == SQLITE_TRACE_STMT && cancelReadAfterRows == 0) ||
        (mask == SQLITE_TRACE_ROW && observedReadRows == cancelReadAfterRows)) {
      readCancellation->request_stop();
    }
  }
  if (mask != SQLITE_TRACE_STMT) return 0;
  if (scanBatchSqlObservation != nullptr) {
    if (sqlText.starts_with("BEGIN")) {
      scanBatchSqlObservation->begins.fetch_add(1, std::memory_order_relaxed);
    } else if (sqlText.starts_with("COMMIT")) {
      scanBatchSqlObservation->commits.fetch_add(1,
                                                  std::memory_order_relaxed);
    } else if (sqlText.starts_with("INSERT INTO chart_meta")) {
      std::lock_guard observationLock(scanBatchSqlObservation->mutex);
      scanBatchSqlObservation->chartMetaInsertExecutions.emplace_back(sqlText);
    }
  }
  std::lock_guard lock(traceMutex);
  tracedStatements.emplace_back(sqlText);
  return 0;
}

int observeAuthorization(void *, int action, const char *first,
                         const char *second,
                         const char *, const char *) {
  if (action == SQLITE_DELETE && first && deniedDeleteTable == first) {
    return SQLITE_DENY;
  }
  if (!deniedChartReadColumn.empty() && action == SQLITE_READ &&
      first != nullptr && second != nullptr &&
      std::string_view(first) == "chart_meta" &&
      deniedChartReadColumn == second) {
    return SQLITE_DENY;
  }
  if (action == SQLITE_SAVEPOINT && first != nullptr && second != nullptr &&
      std::string_view(first) == "RELEASE" &&
      std::string_view(second) == "chart_metadata_rebuild_migration") {
    int remaining = chartMetadataReleasesToDeny.load(std::memory_order_relaxed);
    while (remaining > 0 &&
           !chartMetadataReleasesToDeny.compare_exchange_weak(
               remaining, remaining - 1, std::memory_order_relaxed)) {
    }
    if (remaining > 0) {
      return SQLITE_DENY;
    }
  }
  if (scanBatchSqlObservation != nullptr && action == SQLITE_INSERT &&
      first != nullptr && std::string_view(first) == "chart_meta") {
    scanBatchSqlObservation->chartMetaInsertPrepares.fetch_add(
        1, std::memory_order_relaxed);
  }
  return SQLITE_OK;
}

int observeConnection(sqlite3 *database, char **,
                      const sqlite3_api_routines *) {
  assert(connectionCount != nullptr);
  connectionCount->fetch_add(1, std::memory_order_relaxed);
  sqlite3_trace_v2(database, SQLITE_TRACE_STMT | SQLITE_TRACE_ROW |
                               SQLITE_TRACE_PROFILE, traceStatement, nullptr);
  sqlite3_set_authorizer(database, observeAuthorization, nullptr);
  return SQLITE_OK;
}

class ScopedConnectionObserver {
public:
  explicit ScopedConnectionObserver(
      std::atomic<int> &count,
      ScanBatchSqlObservation *scanObservation = nullptr,
      int deniedChartMetadataReleases = 0) {
    assert(connectionCount == nullptr);
    assert(scanBatchSqlObservation == nullptr);
    connectionCount = &count;
    scanBatchSqlObservation = scanObservation;
    chartMetadataReleasesToDeny.store(deniedChartMetadataReleases,
                                      std::memory_order_relaxed);
    {
      std::lock_guard lock(traceMutex);
      tracedStatements.clear();
    }
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(
               reinterpret_cast<void (*)()>(observeConnection)) == SQLITE_OK);
  }

  ~ScopedConnectionObserver() {
    sqlite3_reset_auto_extension();
    connectionCount = nullptr;
    scanBatchSqlObservation = nullptr;
    chartMetadataReleasesToDeny.store(0, std::memory_order_relaxed);
  }
};

bool traced(std::string_view expected) {
  std::lock_guard lock(traceMutex);
  for (const auto &statement : tracedStatements) {
    if (statement.find(expected) != std::string::npos) {
      return true;
    }
  }
  return false;
}

std::string tracedStatementContaining(std::string_view expected) {
  std::lock_guard lock(traceMutex);
  for (const auto &statement : tracedStatements) {
    if (statement.find(expected) != std::string::npos) {
      return statement;
    }
  }
  return {};
}

std::string tracedStatementStartingWith(std::string_view expected) {
  std::lock_guard lock(traceMutex);
  for (const auto &statement : tracedStatements) {
    if (statement.starts_with(expected)) return statement;
  }
  return {};
}

bms_parser::ChartMeta chartMeta(const std::filesystem::path &root) {
  bms_parser::ChartMeta meta;
  meta.BmsPath = root / "chart.bms";
  meta.Folder = root;
  meta.MD5 = "11111111111111111111111111111111";
  meta.SHA256 =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  meta.Title = "Session Chart";
  meta.Artist = "Repository Test";
  meta.TotalNotes = 100;
  return meta;
}

void testStorageSourceRevisionIncludesSecondaryCharts() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  auto first = chartMeta(temporary.path() / "song");
  auto secondary = first; secondary.BmsPath = first.Folder / "secondary.bms";
  auto unrelated = chartMeta(temporary.path() / "other");
  assert(session->InsertChartMeta(first) && session->InsertChartMeta(secondary) && session->InsertChartMeta(unrelated));
  const auto before = repository.GetLibraryRevision();
  secondary.MD5 = "22222222222222222222222222222222";
  auto batch = session->BeginScanBatch();
  assert(batch && batch->UpsertChart(secondary, std::nullopt, false));
  assert(repository.GetLibraryRevision() == before);
  assert(batch->Commit());
  const auto changes = repository.GetLibraryChangesSince(before);
  assert(changes.revision > before && !changes.unknown);
  assert(changes.roots == std::vector<std::filesystem::path>{first.Folder});
  assert(session->CountAllChartMeta() == 3);
  repository.NotifyStorageSourceRefresh({unrelated.Folder});
  assert(repository.GetLibraryChangesSince(changes.revision).roots ==
      std::vector<std::filesystem::path>{unrelated.Folder});
  assert(repository.GetLibraryChangesSince(before).roots.size() == 2);
  std::vector<std::filesystem::path> overflow;
  for (int i = 0; i < 4097; ++i) overflow.push_back(temporary.path() / std::to_string(i));
  repository.NotifyStorageSourceRefresh(overflow);
  assert(repository.GetLibraryChangesSince(changes.revision).unknown);
}

void testScanBatchCommitAndRollback() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  auto meta = chartMeta(temporary.path());
  meta.TotalLandmineNotes = 3;
  meta.RandomValues = {2};
  meta.MostPrevalentBpm = 175.5;
  const ChartScanCheckpoint checkpoint{
      .found = true,
      .scanSignature = "repository-test",
      .phase = "individual",
      .nextIndex = 1,
      .lastPath = meta.BmsPath,
  };
  auto batch = session->BeginScanBatch();
  assert(batch.has_value());
  assert(batch->UpsertChart(meta, std::nullopt, false,
                            {.hasBpmStop = true,
                             .hasScrollChange = true,
                             .hasBga = true}));
  assert(batch->CheckpointAndContinue(checkpoint));
  assert(batch->Commit());
  assert(session->CountAllChartMeta() == 1);
  std::vector<ChartMetaRecord> records;
  session->QueryChartMeta({}, records);
  assert(records.size() == 1);
  assert(records.front().hasBpmStop);
  assert(records.front().hasScrollChange);
  assert(records.front().hasBga);
  assert(records.front().meta.TotalLandmineNotes == 3);
  assert(records.front().hasRandomSequence);
  assert(records.front().meta.MostPrevalentBpm == 175.5);

  auto rollback = session->BeginScanBatch();
  assert(rollback.has_value());
  assert(rollback->DeleteChart(meta.BmsPath));
  rollback.reset();
  assert(session->CountAllChartMeta() == 1);
}

void testScanBatchRetainsSessionStorage() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());
  auto batch = session->BeginScanBatch();
  assert(batch.has_value());
  session.reset();

  auto meta = chartMeta(temporary.path());
  assert(batch->UpsertChart(meta, std::nullopt));
  assert(batch->Commit());

  auto verification = repository.OpenSession();
  assert(verification.has_value());
  assert(verification->CountAllChartMeta() == 1);
}

void testScanBatchUpsertPreservesExistingAddDate() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  auto meta = chartMeta(temporary.path());
  auto first = session->BeginScanBatch();
  assert(first.has_value());
  assert(first->UpsertChart(meta, std::nullopt));
  assert(first->Commit());

  {
    Database database = openDatabase(databasePath);
    assert(database);
    assert(execute(database.get(), "UPDATE chart_meta SET add_date=123456"));
  }
  meta.Title = "Reindexed";
  auto second = session->BeginScanBatch();
  assert(second.has_value());
  assert(second->UpsertChart(meta, std::nullopt));
  assert(second->Commit());

  std::vector<ChartMetaRecord> records;
  session->QueryChartMeta({}, records);
  assert(records.size() == 1);
  assert(records.front().meta.Title == "Reindexed");
  assert(records.front().addDateSeconds == 123456);
}

void testScanBatchReusesPreparedInsertAndTransaction() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScanBatchSqlObservation observation;
  ScopedConnectionObserver observer(connections, &observation);

  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  const int prepareBaseline =
      observation.chartMetaInsertPrepares.load(std::memory_order_relaxed);
  const int beginBaseline = observation.begins.load(std::memory_order_relaxed);
  const int commitBaseline =
      observation.commits.load(std::memory_order_relaxed);
  std::size_t executionBaseline = 0;
  {
    std::lock_guard lock(observation.mutex);
    executionBaseline = observation.chartMetaInsertExecutions.size();
  }

  auto batch = session->BeginScanBatch();
  assert(batch.has_value());
  for (int i = 0; i < 100; ++i) {
    auto meta = chartMeta(temporary.path());
    meta.BmsPath = temporary.path() / ("batch-" + std::to_string(i) + ".bms");
    assert(batch->UpsertChart(meta, std::nullopt));
  }
  assert(batch->ChangedCount() == 100);
  assert(batch->Commit());

  assert(observation.chartMetaInsertPrepares.load(std::memory_order_relaxed) -
             prepareBaseline ==
         1);
  assert(observation.begins.load(std::memory_order_relaxed) - beginBaseline ==
         1);
  assert(observation.commits.load(std::memory_order_relaxed) -
             commitBaseline ==
         1);
  {
    std::lock_guard lock(observation.mutex);
    assert(observation.chartMetaInsertExecutions.size() - executionBaseline ==
           100);
    const std::string &expected =
        observation.chartMetaInsertExecutions[executionBaseline];
    for (std::size_t i = executionBaseline;
         i < observation.chartMetaInsertExecutions.size(); ++i) {
      assert(observation.chartMetaInsertExecutions[i] == expected);
    }
  }
  assert(session->CountAllChartMeta() == 100);
}

struct SessionConnectionObservation {
  int opened = 0, closed = 0;
  bool pendingStatementsAtClose = false;
  sqlite3 *live = nullptr;
};
SessionConnectionObservation *sessionConnectionObservation = nullptr;

int observeSessionConnection(sqlite3 *database, char **,
                              const sqlite3_api_routines *) {
  auto *observation = sessionConnectionObservation;
  assert(observation && !observation->live);
  ++observation->opened;
  observation->live = database;
  // These callbacks do not allocate or throw across SQLite while a C++
  // allocation failure is armed. CLOSE is reported before SQLite's busy check.
  sqlite3_trace_v2(database, SQLITE_TRACE_CLOSE,
      [](unsigned, void *context, void *database, void *) {
        auto &observation = *static_cast<SessionConnectionObservation *>(context);
        observation.pendingStatementsAtClose |=
            sqlite3_next_stmt(static_cast<sqlite3 *>(database), nullptr) != nullptr;
        ++observation.closed;
        observation.live = nullptr;
        return 0;
      }, observation);
  return SQLITE_OK;
}

void testSessionConstructionFailuresCloseTheConnection() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  { auto warm = repository.OpenSession(); assert(warm); }

  SessionConnectionObservation observation;
  assert(connectionCount == nullptr && sessionConnectionObservation == nullptr);
  sessionConnectionObservation = &observation;
  assert(sqlite3_auto_extension(
      reinterpret_cast<void (*)()>(observeSessionConnection)) == SQLITE_OK);
  const auto unregisterObserver = makeScopeExit([] {
    sqlite3_cancel_auto_extension(reinterpret_cast<void (*)()>(observeSessionConnection));
    sessionConnectionObservation = nullptr;
  });
  int leakedConnections = 0, rejectedOwnedConnections = 0;
  bool reachedSuccess = false;
  for (std::size_t index = 0; index < 128; ++index) {
    observation = {};
    std::optional<ChartRepository::Session> session;
    bool threw = false;
    {
      test_support::FailAllocationAfter failure(index);
      try { session = repository.OpenSession(); }
      catch (const std::bad_alloc &) { threw = true; }
    }
    if (threw && observation.opened > 0) ++rejectedOwnedConnections;
    if (!threw) assert(session && session->CountAllChartMeta() == 0);
    session.reset();
    if (observation.live) {
      ++leakedConnections;
      std::cerr << "Session allocation " << index << " leaked its SQLite connection\n";
      // Clean the observed unowned test connection so the negative control can
      // identify both allocation gaps without leaving resources behind.
      const int closed = sqlite3_close(observation.live);
      assert(closed == SQLITE_OK);
    }
    assert(observation.opened == observation.closed && !observation.pendingStatementsAtClose);
    if (!threw) {
      reachedSuccess = true;
      break;
    }
    {
      auto retry = repository.OpenSession();
      assert(retry && retry->CountAllChartMeta() == 0);
    }
    assert(observation.opened == observation.closed && !observation.live &&
           !observation.pendingStatementsAtClose);
  }
  assert(reachedSuccess && rejectedOwnedConnections >= 2);
  assert(leakedConnections == 0 && "session construction must retain connection ownership");
}

void testSessionRoundTripAndReadinessCost() {
  TempDirectory temporary;
  const auto path = temporary.path() / "chart.db";
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);

  ChartRepository repository(path);
  assert(repository.DatabasePath() == path);
  assert(repository.EnsureReady());
  const int readyConnections = connections.load(std::memory_order_relaxed);
  assert(readyConnections > 0);
  assert(repository.EnsureReady());
  assert(connections.load(std::memory_order_relaxed) == readyConnections);
  assert(traced("PRAGMA synchronous=NORMAL"));

  auto first = repository.OpenSession();
  auto second = repository.OpenSession();
  assert(first.has_value());
  assert(second.has_value());
  auto meta = chartMeta(temporary.path());
  meta.Rank = 150;
  meta.RankType = bms_parser::JudgeRankType::DefExRank;
  assert(first->InsertChartMeta(meta));
  assert(first->CountAllChartMeta() == 1);
  assert(second->CountAllChartMeta() == 1);

  ChartMetaQuery query;
  query.limit = 64;
  std::vector<ChartMetaRecord> page;
  first->QueryChartMeta(query, page);
  assert(page.size() == 1);
  assert(page.front().meta.Rank == 150);
  assert(page.front().meta.RankType == bms_parser::JudgeRankType::DefExRank);
  assert(first->FindChartMetaIndex(query, meta.BmsPath) == 0);
  first.reset();
  second.reset();

  const int beforeShortSessions =
      connections.load(std::memory_order_relaxed);
  for (int i = 0; i < 10; ++i) {
    auto session = repository.OpenSession();
    assert(session.has_value());
  }
  assert(connections.load(std::memory_order_relaxed) ==
         beforeShortSessions + 10);

  Database inspection = openDatabase(path);
  assert(inspection);
  assert(queryInt(inspection.get(), "PRAGMA user_version") == kExpectedChartSchemaVersion);
  SqliteStatementHandle journalMode;
  assert(prepareSqliteStatement(inspection.get(), "PRAGMA journal_mode",
                                journalMode) == SQLITE_OK);
  assert(sqlite3_step(journalMode.get()) == SQLITE_ROW);
  assert(sqliteColumnString(journalMode.get(), 0) == "wal");
}

void testSelectChartMetaByPathsHydratesInInputOrder() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  auto first = chartMeta(temporary.path());
  first.BmsPath = temporary.path() / "first.bms";
  first.StageFile = "first-stage.png";
  first.Title = "First title";
  first.SubTitle = "First subtitle";
  first.Artist = "First artist";
  first.KeyMode = 7;
  first.TotalNotes = 701;
  first.MD5 = "11111111111111111111111111111111";
  first.SHA256 =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  auto second = chartMeta(temporary.path());
  second.BmsPath = temporary.path() / "second.bms";
  second.StageFile = "second-stage.png";
  second.Title = "Second title";
  second.SubTitle = "Second subtitle";
  second.Artist = "Second artist";
  second.KeyMode = 14;
  second.TotalNotes = 1402;
  second.MD5 = "22222222222222222222222222222222";
  second.SHA256 =
      "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  assert(session->InsertChartMeta(first));
  assert(session->InsertChartMeta(second));

  {
    Database reviewDatabase = openDatabase(databasePath);
    assert(reviewDatabase);
    assert(execute(
        reviewDatabase.get(),
        "INSERT INTO review(sha256, favorite) VALUES('" + first.SHA256 +
            "', 9),('" + second.SHA256 + "', 6)"));
  }

  const auto missing = temporary.path() / "missing.bms";
  const std::array requestedPaths{first.BmsPath, second.BmsPath,
                                  first.BmsPath, missing};
  const auto loaded = session->SelectChartMetaByPaths(requestedPaths);
  assert(loaded.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(loaded.records.size() == 2);
  assert(loaded.records[0].meta.BmsPath == first.BmsPath);
  assert(loaded.records[0].meta.StageFile == first.StageFile);
  assert(loaded.records[0].meta.Title == first.Title);
  assert(loaded.records[0].meta.SubTitle == first.SubTitle);
  assert(loaded.records[0].meta.Artist == first.Artist);
  assert(loaded.records[0].meta.KeyMode == first.KeyMode);
  assert(loaded.records[0].meta.MD5 == first.MD5);
  assert(loaded.records[0].meta.SHA256 == first.SHA256);
  assert(loaded.records[0].meta.TotalNotes == first.TotalNotes);
  assert(loaded.records[0].songReviewFavorite == 9);
  assert(loaded.records[1].meta.BmsPath == second.BmsPath);
  assert(loaded.records[1].meta.StageFile == second.StageFile);
  assert(loaded.records[1].meta.TotalNotes == second.TotalNotes);
  assert(loaded.records[1].songReviewFavorite == 6);
  assert(loaded.missingPaths == 1);

  const auto empty = session->SelectChartMetaByPaths({});
  assert(empty.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(empty.records.empty());
  assert(empty.missingPaths == 0);

  std::vector<std::filesystem::path> oversizedPaths;
  oversizedPaths.reserve(16'385);
  for (int index = 0; index < 16'385; ++index) {
    oversizedPaths.push_back(temporary.path() /
                             ("oversized-" + std::to_string(index) + ".bms"));
  }
  const auto oversized = session->SelectChartMetaByPaths(oversizedPaths);
  assert(oversized.status == ChartMetaPathBatchReadStatus::Invalid);
  assert(oversized.records.empty());

  Database database = openDatabase(databasePath);
  assert(database);
  assert(execute(database.get(), "DROP TABLE chart_meta"));
  const std::array failurePath{first.BmsPath};
  const auto storageFailure = session->SelectChartMetaByPaths(failurePath);
  assert(storageFailure.status == ChartMetaPathBatchReadStatus::StorageFailure);
  assert(storageFailure.records.empty());
}

void testFavoriteToggleMaintainsSongReviewChartBit() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  auto meta = chartMeta(temporary.path());
  assert(session->InsertChartMeta(meta));
  assert(session->SetFavorite(meta, true));
  const std::array paths{meta.BmsPath};
  auto loaded = session->SelectChartMetaByPaths(paths);
  assert(loaded.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(loaded.records.size() == 1);
  assert(loaded.records.front().songReviewFavorite == 2);
  ChartMetaQuery query;
  query.rawSongData = true;
  std::vector<ChartMetaRecord> raw;
  session->QueryChartMeta(query, raw);
  assert(raw.size() == 1 && raw.front().favorite);
  assert(loaded.records.front().favorite == raw.front().favorite);

  {
    Database reviewDatabase = openDatabase(databasePath);
    assert(reviewDatabase);
    assert(execute(reviewDatabase.get(),
                   "UPDATE review SET favorite=15 WHERE sha256='" +
                       meta.SHA256 + "'"));
  }
  assert(session->SetFavorite(meta, false));
  loaded = session->SelectChartMetaByPaths(paths);
  assert(loaded.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(loaded.records.size() == 1);
  assert(loaded.records.front().songReviewFavorite == 13);
  raw.clear();
  session->QueryChartMeta(query, raw);
  assert(raw.size() == 1 && !raw.front().favorite);
  assert(loaded.records.front().favorite == raw.front().favorite);
}

void testFavoriteFollowsMovedChartAcrossPathReuse() {
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  TempDirectory temporary;
  const auto path = temporary.path() / "chart.db";
  ChartRepository repository(path);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  auto db = openDatabase(path);
  auto original = chartMeta(temporary.path() / "old");
  assert(session->InsertChartMeta(original));
  assert(session->SetFavorite(original, true));
  assert(execute(db.get(), "UPDATE chart_favorites SET added_at='2000-01-01'"));
  assert(session->DeleteChartMeta(original.BmsPath));
  auto moved = chartMeta(temporary.path() / "moved");
  auto replacement = original;
  replacement.SHA256 = std::string(64, 'b'); // The MD5 alone is ambiguous.
  assert(session->InsertChartMeta(moved));
  assert(session->InsertChartMeta(replacement));
  assert(session->SetSongReviewFavorite(replacement.SHA256, 13));
  auto checkOriginal = [&] {
    std::vector<ChartMetaRecord> rows;
    session->QueryChartMeta({.favoritesOnly = true}, rows);
    assert(rows.size() == 1 && rows[0].meta.BmsPath == moved.BmsPath);
    assert(rows[0].songReviewFavorite == 2);
    assert(session->CountFavoriteCharts() == 1);
    std::vector<MusicTrackRecord> tracks;
    session->SelectFavoriteMusicTracks(tracks);
    assert(tracks.size() == 1 &&
           tracks[0].representativeChart.BmsPath == moved.BmsPath);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_favorites "
                              "WHERE added_at='2000-01-01'") == 1);
  };
  checkOriginal();
  assert(session->SetFavorite(replacement, false));
  checkOriginal();
  assert(execute(db.get(), "CREATE TRIGGER fail_star BEFORE INSERT ON chart_favorites "
                           "BEGIN SELECT RAISE(ABORT, 'injected'); END"));
  assert(!session->SetFavorite(replacement, true));
  assert(queryString(db.get(), "SELECT chart_path FROM chart_favorites") ==
         fspath_to_utf8(original.BmsPath));
  assert(execute(db.get(), "DROP TRIGGER fail_star"));
  assert(session->SetFavorite(replacement, true));
  assert(session->CountFavoriteCharts() == 2);
  assert(session->SetFavorite(replacement, false));
  checkOriginal();
  assert(queryString(db.get(), "SELECT chart_path FROM chart_favorites") ==
         fspath_to_utf8(moved.BmsPath));
  assert(queryInt(db.get(), ("SELECT favorite FROM review WHERE sha256='" +
                             replacement.SHA256 + "'").c_str()) == 13);

  // A missing chart may return at a previously unknown location.
  assert(session->DeleteChartMeta(moved.BmsPath));
  replacement.BmsPath = moved.BmsPath;
  assert(session->InsertChartMeta(replacement));
  assert(session->SetFavorite(replacement, true));
  assert(session->SetFavorite(replacement, false));
  moved = chartMeta(temporary.path() / "return");
  assert(session->InsertChartMeta(moved));
  checkOriginal();
  assert(session->SetFavorite(moved, true));
  checkOriginal();
  assert(execute(db.get(),
      "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<5000) "
      "INSERT INTO chart_meta(path,md5,sha256) SELECT 'other/'||i,printf('%032x',i),"
      "printf('%064x',i) FROM n"));
  scopedScanFullSteps = scopedScanVmSteps = 0;
  observingScopedScan = true;
  assert(session->CountFavoriteCharts() == 1);
  observingScopedScan = false;
  assert(scopedScanVmSteps > 0 && scopedScanFullSteps < 32);
  assert(session->SetFavorite(moved, false));
  assert(session->CountFavoriteCharts() == 0);
  assert(execute(db.get(),
                 "INSERT INTO chart_favorites(chart_path) VALUES ('old/song.bms');"
                 "INSERT INTO chart_meta(path,md5,sha256) "
                 "VALUES ('Documents/BMS/old/song.bms','','')"));
  assert(session->CountFavoriteCharts() == 1);
  bms_parser::ChartMeta legacy;
  legacy.BmsPath = "Documents/BMS/old/song.bms";
  assert(session->SetFavorite(legacy, false));
  assert(session->CountFavoriteCharts() == 0);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM review WHERE sha256=''") == 0);
}

void testSongReviewFavoritePersistsExactSourceBitfield() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  auto meta = chartMeta(temporary.path());
  assert(session->InsertChartMeta(meta));
  assert(session->SetSongReviewFavorite(meta.SHA256, 13));
  const std::array paths{meta.BmsPath};
  auto loaded = session->SelectChartMetaByPaths(paths);
  assert(loaded.status == ChartMetaPathBatchReadStatus::Loaded);
  assert(loaded.records.size() == 1);
  assert(loaded.records.front().songReviewFavorite == 13);

  assert(session->SetSongReviewFavorite(meta.SHA256, 2));
  loaded = session->SelectChartMetaByPaths(paths);
  assert(loaded.records.front().songReviewFavorite == 2);
  assert(session->SetSongReviewFavorite({}, 15));
}

void testSelectChartMetaByHashUsesDurableIndexedIdentity() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session.has_value());

  const std::string shaA(64, 'a');
  const std::string shaB(64, 'b');
  const std::string md5A(32, '1');
  const std::string md5B(32, '2');

  auto second = chartMeta(temporary.path());
  second.BmsPath = temporary.path() / "z-second.bms";
  second.SHA256 = shaA;
  second.MD5 = md5A;
  auto first = second;
  first.BmsPath = temporary.path() / "a-first.bms";
  auto md5Fallback = chartMeta(temporary.path());
  md5Fallback.BmsPath = temporary.path() / "md5-fallback.bms";
  md5Fallback.SHA256 = shaB;
  md5Fallback.MD5 = md5B;
  assert(session->InsertChartMeta(second));
  assert(session->InsertChartMeta(first));
  assert(session->InsertChartMeta(md5Fallback));

  const auto shaMatches = session->SelectChartMetaByHash(
      "  " + std::string(64, 'A') + "\n", md5B);
  assert(shaMatches.size() == 2);
  assert(shaMatches[0].BmsPath == first.BmsPath);
  assert(shaMatches[1].BmsPath == second.BmsPath);

  const auto md5Matches = session->SelectChartMetaByHash({},
                                                         " " + md5B + " ");
  assert(md5Matches.size() == 1);
  assert(md5Matches.front().BmsPath == md5Fallback.BmsPath);

  assert(session->SelectChartMetaByHash(std::string(64, 'c'), md5B).empty());
  assert(session->SelectChartMetaByHash("invalid", "also-invalid").empty());
  assert(session->SelectChartMetaByHash({}, {}).empty());
}

void testRejectedFamiliesRemainUnchanged() {
  TempDirectory temporary;

  const auto futurePath = temporary.path() / "future" / "chart.db";
  {
    Database database = openDatabase(futurePath);
    assert(database);
    assert(execute(database.get(),
                   "CREATE TABLE sentinel(value TEXT);"
                   "INSERT INTO sentinel VALUES('unchanged');"
                   "PRAGMA user_version=" + std::to_string(kExpectedChartSchemaVersion + 1)));
  }
  const auto futureBefore =
      repository_test::rawDatabaseFamilySnapshot(futurePath);
  ChartRepository future(futurePath);
  assert(!future.EnsureReady());
  assert(repository_test::rawDatabaseFamilySnapshot(futurePath) ==
         futureBefore);

  const auto corruptPath = temporary.path() / "corrupt" / "chart.db";
  std::filesystem::create_directories(corruptPath.parent_path());
  {
    std::array<char, 100> bytes{};
    constexpr std::string_view header("SQLite format 3\0", 16);
    std::copy(header.begin(), header.end(), bytes.begin());
    std::ofstream output(corruptPath, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }
  const auto corruptBefore =
      repository_test::rawDatabaseFamilySnapshot(corruptPath);
  ChartRepository corrupt(corruptPath);
  assert(!corrupt.EnsureReady());
  assert(repository_test::rawDatabaseFamilySnapshot(corruptPath) ==
         corruptBefore);
}

void testChartQueryBehaviorMatrix() {
  TempDirectory temporary;
  const auto chartPath = temporary.path() / "chart.db";
  const auto scorePath = temporary.path() / "score.db";
  ChartRepository charts(chartPath);
  assert(charts.EnsureReady());
  ScoreRepository scores(scorePath);
  scores.SetChartDatabasePath(chartPath);
  assert(scores.EnsureSchema());

  constexpr std::string_view md5A = "11111111111111111111111111111111";
  constexpr std::string_view md5B = "22222222222222222222222222222222";
  constexpr std::string_view md5C = "33333333333333333333333333333333";
  constexpr std::string_view md5D = "44444444444444444444444444444444";
  constexpr std::string_view shaA =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  constexpr std::string_view shaB =
      "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  constexpr std::string_view shaC =
      "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
  constexpr std::string_view shaD =
      "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd";

  seedChartScore(scorePath, "alpha.bms", md5A, shaA, 1, 1, 100, 0);
  seedChartScore(scorePath, "beta.bms", md5B, shaB, 1, 3, 300);
  seedChartScore(scorePath, "gamma.bms", md5C, shaC, 1, 2, 200, 0);
  {
    Database database = openDatabase(chartPath);
    assert(database);
    assert(execute(
        database.get(),
        "INSERT INTO chart_meta(path,md5,sha256,title,subtitle,genre,"
        "artist,sub_artist,level,bpm,min_bpm,max_bpm,ln_mode,"
        "total_long_notes,total_backspin_notes,source_priority,"
        "source_archive_size) VALUES"
        "('alpha.bms','" +
            std::string(md5A) + "','" + std::string(shaA) +
            "','Alpha','','','Artist A','',2,120,120,120,0,1,0,0,0),"
            "('beta.bms','" +
            std::string(md5B) + "','" + std::string(shaB) +
            "','Beta','','','Artist B','',7,180,180,180,0,1,0,0,0),"
            "('gamma.bms','" +
            std::string(md5C) + "','" + std::string(shaC) +
            "','Gamma','','','Artist C','',12,240,240,240,0,1,0,0,0),"
            "('delta.bms','" +
            std::string(md5D) + "','" + std::string(shaD) +
            "','Delta','','','Artist D','',9,90,90,90,0,1,0,0,0);"
            "INSERT INTO chart_favorites(chart_path,chart_md5,"
            "chart_sha256) VALUES('gamma.bms','" +
            std::string(md5C) + "','" + std::string(shaC) + "')"));
    assert(execute(database.get(),
        "UPDATE chart_meta SET total_notes = 125 WHERE path = 'gamma.bms'"));
  }

  const ir::IrRemoteScore remoteOnly{
      .remoteUserId = 42,
      .game = "bms-7k",
      .remoteScoreId = "remote-only-hard",
      .remoteChartId = "remote-delta",
      .chartMd5 = std::string(md5D),
      .chartSha256 = std::string(shaD),
      .title = "Delta",
      .artist = "Artist D",
      .service = "Bokutachi",
      .noteCount = 100,
      .score = 180,
      .lampRank = kClearTypeHardClearRank,
      .timeAddedUnixMillis = 1'000,
  };
  assert(scores
             .ReplaceImportedIrScores("tachi", "https://boku.tachi.ac", 1,
                                      std::span{&remoteOnly, 1})
             .status == ImportedIrScoreProjectionStatus::Applied);

  auto session = charts.OpenSession(&scores);
  assert(session.has_value());
  const auto checkQuery = [&](const ChartMetaQuery &query,
                              const std::vector<std::string> &expectedPaths,
                              int expectedCount, int expectedStartIndex) {
    std::vector<ChartMetaRecord> records;
    session->QueryChartMeta(query, records);
    std::vector<std::string> actualPaths;
    actualPaths.reserve(records.size());
    for (const auto &record : records) {
      actualPaths.push_back(
          chart_storage_identity::StoredPathText(record.meta.BmsPath));
    }
    if (actualPaths != expectedPaths) {
      std::cerr << "Unexpected chart query paths:";
      for (const auto &path : actualPaths) {
        std::cerr << ' ' << path;
      }
      std::cerr << std::endl;
    }
    assert(actualPaths == expectedPaths);
    assert(session->CountChartMeta(query) == expectedCount);
    for (std::size_t i = 0; i < records.size(); ++i) {
      assert(session->FindChartMetaIndex(query, records[i].meta.BmsPath) ==
             expectedStartIndex + static_cast<int>(i));
    }
  };

  ChartMetaQuery query;
  checkQuery(query,
             {"alpha.bms", "beta.bms", "delta.bms", "gamma.bms"}, 4,
             0);

  query.limit = 1;
  query.offset = 1;
  checkQuery(query, {"beta.bms"}, 4, 1);

  query = {};
  query.keyword = "Artist B";
  checkQuery(query, {"beta.bms"}, 1, 0);

  query = {};
  query.bpmMin = 170.0;
  query.bpmMax = 200.0;
  checkQuery(query, {"beta.bms"}, 1, 0);

  query = {};
  query.favoritesOnly = true;
  checkQuery(query, {"gamma.bms"}, 1, 0);

  query = {};
  query.clearMarkFilter = true;
  query.clearMarkRank = 3;
  query.selectedLongNoteMode = 1;
  checkQuery(query, {"beta.bms"}, 1, 0);

  query = {};
  query.sortCriterion = ChartRecordSortCriterion::Rate;
  query.sortDirection = ChartRecordSortDirection::Descending;
  query.selectedLongNoteMode = 1;
  checkQuery(query,
             {"delta.bms", "gamma.bms", "beta.bms", "alpha.bms"}, 4,
             0);

  chart_library::FolderClearDataByLongNoteMode folderData;
  {
    auto prepared = scores.PrepareScoreQueryDatabase(*session);
    assert(!prepared.error().has_value());
    const auto projectedClearRanks = scores.LoadBestClearRanks(
        *session, score_cache_queries::kScoreDatabaseSchema);
    const auto localClearRanks = scores.LoadLocalBestClearRanks(
        *session, score_cache_queries::kScoreDatabaseSchema);
    folderData = session->LoadFolderClearDataByLongNoteMode(
        projectedClearRanks, localClearRanks);
  }
  ChartMetaQuery hardQuery;
  hardQuery.clearMarkFilter = true;
  hardQuery.clearMarkRank = kClearTypeHardClearRank;
  hardQuery.selectedLongNoteMode = 1;
  checkQuery(hardQuery, {"delta.bms"}, 1, 0);
  const auto &allCounts =
      folderData.clearMarkCounts[long_note_mode::kLnValue].at("all");
  const auto hardCount = allCounts.find(kClearTypeHardClearRank);
  assert(hardCount != allCounts.end() && hardCount->second == 1);

  // Rate ordering must differ from raw EX-score ordering, retain unknown
  // rates at the end in either direction, and use chart notes for legacy bests.
  session.reset();
  {
    Database database = openDatabase(chartPath);
    assert(execute(database.get(),
        "INSERT INTO chart_meta(path,md5,sha256,title,total_notes,source_priority,"
        "source_archive_size) VALUES ('epsilon.bms',"
        "'55555555555555555555555555555555',"
        "'eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee',"
        "'Epsilon',100,0,0)"));
  }
  session = charts.OpenSession(&scores);
  assert(session.has_value());
  const std::vector<std::string> descending = {
      "delta.bms", "gamma.bms", "beta.bms", "alpha.bms", "epsilon.bms"};
  const std::vector<std::string> ascending = {
      "beta.bms", "gamma.bms", "delta.bms", "alpha.bms", "epsilon.bms"};
  checkQuery(query, descending, 5, 0);
  query.sortDirection = ChartRecordSortDirection::Ascending;
  checkQuery(query, ascending, 5, 0);
  query.limit = 1;
  query.offset = 1;
  checkQuery(query, {"gamma.bms"}, 5, 1);
  query.limit = 0;
  query.offset = 0;

  difficulty_table::Document table;
  table.name = "Rate sorting";
  table.symbol = "R";
  table.sourceUrl = "https://table.example/rate.json";
  table.dataUrl = "https://table.example/rate-data.json";
  table.levelOrder = {"1"};
  for (const auto &[md5, sha, title] : {
           std::tuple{md5A, shaA, "Alpha"}, std::tuple{md5B, shaB, "Beta"},
           std::tuple{md5C, shaC, "Gamma"}, std::tuple{md5D, shaD, "Delta"},
           std::tuple{std::string_view("55555555555555555555555555555555"),
                      std::string_view("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"),
                      "Epsilon"}}) {
    table.charts.push_back({.level = "1", .md5 = std::string(md5),
                            .sha256 = std::string(sha), .title = title});
  }
  table.courses = {{.name = "Rate course", .groupName = "Courses",
                     .level = "1", .charts = table.charts}};
  assert(session->ReplaceDifficultyTable(table));
  const auto tables = session->SelectDifficultyTables();
  assert(tables.size() == 1);
  query.tableId = tables.front().id;
  query.tableLevel = "1";
  checkQuery(query, ascending, 5, 0);
  query.sortDirection = ChartRecordSortDirection::Descending;
  checkQuery(query, descending, 5, 0);
  const auto courses = session->SelectDifficultyCourses(tables.front().id, "Courses");
  assert(courses.size() == 1);
  query.tableId = 0;
  query.tableLevel.clear();
  query.courseId = courses.front().id;
  checkQuery(query, descending, 5, 0);
  query.sortDirection = ChartRecordSortDirection::Ascending;
  checkQuery(query, ascending, 5, 0);

  // Exercise canonical and old lamp IDs through real library/table queries.
  seedChartScore(scorePath, "alpha.bms", md5A, shaA, 1, 150, 100);
  {
    auto db = openDatabase(scorePath);
    assert(execute(db.get(), R"sql(UPDATE scores SET eligibility=1,
        provenance_json='{"autoPlay":false,"practice":false,"judgeWindowScalePercent":100}'
        WHERE clear_type=150)sql"));
    assert(execute(db.get(), "UPDATE score_summary_revisions SET revision=2 WHERE name='clear_lamp_order'"));
    assert(!score_cache_queries::ensureScoreSummarySchema(db.get()).has_value());
  }
  seedChartScore(scorePath, "beta.bms", md5B, shaB, 1, 100, 300);
  for (const bool tableScope : {false, true}) {
    query = {};
    query.selectedLongNoteMode = 1;
    query.tableId = tableScope ? tables.front().id : 0;
    query.tableLevel = tableScope ? "1" : "";
    query.clearMarkFilter = true;
    query.clearMarkRank = 100;
    query.clearMarkOrAbove = true;
    query.sortCriterion = ChartRecordSortCriterion::ClearMark;
    query.sortDirection = ChartRecordSortDirection::Ascending;
    checkQuery(query, {"beta.bms", "delta.bms"}, 2, 0);
    query.clearMarkRank = 50;
    checkQuery(query, {"alpha.bms", "beta.bms", "delta.bms"}, 3, 0);
    query.clearMarkOrAbove = false;
    checkQuery(query, {"alpha.bms"}, 1, 0);
    query.clearMarkRank = 150;
    checkQuery(query, {"alpha.bms"}, 1, 0);
    query.clearMarkRank = 100;
    query.clearMarkOrBelow = true;
    query.keyword = "Artist";
    // Title/artist rows include no-play Epsilon; exclude it by its empty artist.
    checkQuery(query, {"gamma.bms", "alpha.bms", "beta.bms"}, 3, 0);
  }
  {
    auto db = openDatabase(scorePath);
    assert(execute(db.get(), "INSERT INTO goal_gauge_best VALUES('" + std::string(shaC) +
        "',1,50,59,60,0,100,1)"));
  }
  assert(session->GoalRecommendationCounts().at(50) == 1);
  assert(session->GoalRecommendationCounts(tables.front().id).at(50) == 1);
  assert(session->GoalRecommendations(50, 0, tables.front().id, true).size() == 1);
  assert(session->GoalRecommendationCounts(-999).empty());
  for (int target : {50, 150}) {
    const auto recommendations = session->GoalRecommendations(target, 0);
    assert(recommendations.size() == 1 && recommendations[0].sha256 == shaC &&
           recommendations[0].target == 50);
  }
  // Filtering and sorting occur before paging, including MD5-only table entries.
  constexpr auto shaE = "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee";
  {
    auto db = openDatabase(scorePath);
    assert(execute(db.get(), "INSERT INTO goal_gauge_best VALUES('" + std::string(shaE) + "',0,50,56,60,0,100,4)"));
  }
  {
    auto db = openDatabase(chartPath);
    assert(execute(db.get(), "UPDATE difficulty_table_entries SET sha256='',sort_order=-1 WHERE sha256='" + std::string(shaE) + "'"));
  }
  const auto nearest = session->GoalRecommendations(50, 0, tables.front().id, false);
  const auto ordered = session->GoalRecommendations(50, 0, tables.front().id, true);
  assert(session->GoalRecommendationCounts(tables.front().id).at(50) == 2);
  assert(nearest.size() == 2 && nearest[0].sha256 == shaC && nearest[1].sha256 == shaE);
  assert(ordered.size() == 2 && ordered[0].sha256 == shaE && ordered[1].sha256 == shaC);
  assert(session->GoalRecommendationCounts(0, shaE).at(50) == 1);
  const auto chartOnly = session->GoalRecommendations(50, 0, 0, false, shaE);
  assert(chartOnly.size() == 1 && chartOnly[0].sha256 == shaE);
  assert(session->GoalRecommendations(50, 1, 0, false, shaE).empty());
  // LN-scoped evidence and shared (no-long-note) evidence filter before counts and paging.
  assert(session->GoalRecommendationCounts(tables.front().id, {}, 1).at(50) == 2);
  assert(session->GoalRecommendationCounts(tables.front().id, {}, 2).at(50) == 1);
  const auto cnRecommendations = session->GoalRecommendations(50, 0, tables.front().id, false, {}, 2);
  assert(cnRecommendations.size() == 1 && cnRecommendations[0].sha256 == shaE);
  assert(session->GoalRecommendations(50, 1, tables.front().id, false, {}, 2).empty());
  assert(session->GoalRecommendationCounts(0, std::string(shaC), 2).empty());
  assert(session->GoalRecommendationCounts(0, "missing-chart").empty());
  assert(session->GoalRecommendations(50, 0, 0, false, "missing-chart").empty());
  {
    auto db = openDatabase(chartPath);
    assert(execute(db.get(), "DELETE FROM difficulty_table_entries WHERE md5='55555555555555555555555555555555'"));
  }
  assert(session->GoalRecommendationCounts(tables.front().id).at(50) == 1);
  assert(session->GoalRecommendations(50, 0, tables.front().id, true).size() == 1);
  {
    auto db = openDatabase(scorePath);
    assert(execute(db.get(), "CREATE TABLE IF NOT EXISTS chart_goals(sha256 TEXT,ln_mode INTEGER,body TEXT,PRIMARY KEY(sha256,ln_mode))"));
    assert(execute(db.get(), "INSERT INTO chart_goals VALUES('" + std::string(shaC) +
        "',1,'{\"lamp\":50,\"numerator\":0,\"denominator\":27}')"));
  }
  assert(!session->GoalRecommendationCounts(tables.front().id).contains(50));
  assert(session->GoalRecommendations(50, 0, tables.front().id, true).empty());

}

void testDifficultyEntriesNeverCombineDifferentChartIdentities() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  auto session = charts.OpenSession();
  assert(session);
  auto a = chartMeta(temporary.path() / "z");
  auto b = chartMeta(temporary.path() / "a");
  a.SHA256.assign(64, 'a');
  a.MD5.assign(32, '1');
  b.SHA256.assign(64, 'b');
  b.MD5.assign(32, '2');
  a.Title = "Local A";
  b.Title = "Local B";
  assert(session->InsertChartMeta(b));
  difficulty_table::Document table;
  table.name = "Conflicting hashes";
  table.symbol = "*";
  table.sourceUrl = "https://table.example/conflicting";
  table.charts = {{.level = "1", .md5 = b.MD5, .sha256 = a.SHA256, .title = "Advertised"}};
  table.courses = {{.name = "Course", .groupName = "Group", .charts = table.charts}};
  assert(session->ReplaceDifficultyTable(table));
  const auto tableId = session->SelectDifficultyTables().at(0).id;
  const auto courseId = session->SelectDifficultyCourses(tableId, "Group").at(0).id;
  const auto rows = [&](const ChartMetaQuery &query) {
    std::vector<ChartMetaRecord> result;
    session->QueryChartMeta(query, result);
    return result;
  };
  for (auto query : {ChartMetaQuery{.tableId = tableId}, ChartMetaQuery{.courseId = courseId}}) {
    const auto row = rows(query).at(0);
    assert(row.meta.BmsPath == b.BmsPath && row.meta.Title == b.Title);
    assert(row.meta.MD5 == b.MD5 && row.meta.SHA256 == b.SHA256);
    assert(row.difficultyTableLabels.ends_with("?"));
    assert(session->FindDifficultyEntryIndex(query, b.SHA256) == 0);
    assert(session->FindDifficultyEntryIndex(query, a.SHA256) == -1);
  }
  assert(session->InsertChartMeta(a));
  for (auto query : {ChartMetaQuery{.tableId = tableId}, ChartMetaQuery{.courseId = courseId}}) {
    const auto row = rows(query).at(0);
    assert(row.unavailable && row.meta.BmsPath.empty() && row.meta.Title == "Advertised");
    assert(row.meta.MD5.empty() && row.meta.SHA256.empty());
    assert(row.difficultyTableLabels.ends_with("!"));
    assert(session->FindDifficultyEntryIndex(query, b.MD5) == -1);
    assert(session->FindDifficultyEntryIndex(query, a.SHA256) == -1);
    query.rawSongData = true;
    assert(rows(query).empty());
  }
  for (const auto &meta : {a, b}) {
    assert(session->DifficultyTableSourcesForChart(meta).empty());
    assert(session->DifficultyTableLabelsForChart(meta).empty());
  }
  assert(rows({}).size() == 2);
  table.charts[0].md5 = a.MD5;
  table.courses[0].charts[0].sha256.clear();
  assert(session->ReplaceDifficultyTable(table));
  assert(rows({.tableId = tableId}).at(0).meta.BmsPath == a.BmsPath);
  assert(rows({.courseTableId = tableId}).at(0).meta.BmsPath == b.BmsPath);
}

void testDifficultyEntryDownloadUrlsFollowTheirSourceRows() {
  TempDirectory temporary;
  const auto chartPath = temporary.path() / "chart.db";
  ChartRepository charts(chartPath);
  assert(charts.EnsureReady());
  auto session = charts.OpenSession();
  assert(session.has_value());

  constexpr std::string_view installedMd5 =
      "11111111111111111111111111111111";
  constexpr std::string_view installedSha =
      "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  auto installed = chartMeta(temporary.path() / "installed");
  installed.MD5 = installedMd5;
  installed.SHA256 = installedSha;
  installed.Title = "Installed";
  assert(session->InsertChartMeta(installed));

  difficulty_table::Document table;
  table.name = "URL table";
  table.symbol = "☆";
  table.sourceUrl = "https://table.example/header.json";
  table.dataUrl = "https://table.example/data.json";
  table.levelOrder = {"1"};
  table.charts = {
      {.level = "1",
       .md5 = std::string(installedMd5),
       .sha256 = std::string(installedSha),
       .title = "Installed table row",
       .url = "https://table.example/installed.zip",
       .urlDiff = "https://table.example/installed-patch.zip"},
      {.level = "1",
       .md5 = "22222222222222222222222222222222",
       .sha256 =
           "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
       .title = "Unavailable table row",
       .url = "https://table.example/unavailable.zip",
       .urlDiff = "https://table.example/unavailable-patch.zip",
       .originalMd5s = std::vector<std::string>{
           std::string(installedMd5)}},
  };
  table.courses = {{
      .name = "URL course",
      .groupName = "Courses",
      .level = "1",
      .trophies = {{.name = "silvermedal",
                    .missRate = 5.0,
                    .scoreRate = 70.0}},
      .charts = {{.level = "1",
                  .md5 = std::string(installedMd5),
                  .sha256 = std::string(installedSha),
                  .title = "Installed course row",
                  .url = "https://course.example/installed.zip",
                  .urlDiff =
                      "https://course.example/installed-patch.zip"}},
  }};
  assert(session->ReplaceDifficultyTable(table));

  const auto tables = session->SelectDifficultyTables();
  assert(tables.size() == 1);
  ChartMetaQuery levelQuery;
  levelQuery.tableId = tables.front().id;
  levelQuery.tableLevel = "1";
  std::vector<ChartMetaRecord> levelRows;
  session->QueryChartMeta(levelQuery, levelRows);
  assert(levelRows.size() == 2);
  assert(levelRows[0].downloadUrl ==
         "https://table.example/installed.zip");
  assert(levelRows[0].appendDownloadUrl ==
         "https://table.example/installed-patch.zip");
  assert(levelRows[1].downloadUrl ==
         "https://table.example/unavailable.zip");
  assert(levelRows[1].appendDownloadUrl ==
         "https://table.example/unavailable-patch.zip");
  assert(levelRows[1].originalMd5s ==
         std::optional<std::vector<std::string>>({std::string(installedMd5)}));

  const auto courses =
      session->SelectDifficultyCourses(tables.front().id, "Courses");
  assert(courses.size() == 1);
  assert(courses.front().trophies.size() == 1);
  assert(courses.front().trophies.front().name == "silvermedal");
  assert(courses.front().trophies.front().missRate == 5.0);
  assert(courses.front().trophies.front().scoreRate == 70.0);
  ChartMetaQuery courseQuery;
  courseQuery.courseId = courses.front().id;
  std::vector<ChartMetaRecord> courseRows;
  session->QueryChartMeta(courseQuery, courseRows);
  assert(courseRows.size() == 1);
  assert(courseRows.front().downloadUrl ==
         "https://course.example/installed.zip");
  assert(courseRows.front().appendDownloadUrl ==
         "https://course.example/installed-patch.zip");

  std::vector<ChartMetaRecord> libraryRows;
  session->QueryChartMeta({}, libraryRows);
  assert(libraryRows.size() == 1);
  assert(libraryRows.front().downloadUrl.empty());
  assert(libraryRows.front().appendDownloadUrl.empty());

  auto copy = installed;
  copy.Folder = temporary.path() / "copy";
  copy.BmsPath = copy.Folder / "chart.bms";
  assert(session->InsertChartMeta(copy));
  const auto scoreFor = [](const bms_parser::ChartMeta &, int) {
    return std::optional<ScoreBestSnapshot>{{.score = 600, .maxScore = 800,
                                            .clearType = kClearTypeHardClearRank}};
  };
  RecentScoreImprovements improvements;
  improvements.lamp[0].insert(std::string(installedSha));
  for (const auto &directory : std::vector<MusicSelectBar>{
           {.kind = skin::MusicSelectBarKind::Folder,
            .directoryPath = temporary.path()},
           {.kind = skin::MusicSelectBarKind::Hash,
            .tableId = tables.front().id, .tableLevel = "1"},
           {.id = {"search:Installed"}, .kind = skin::MusicSelectBarKind::SearchWord},
           {.id = {"command:lamp-update:0"},
            .kind = skin::MusicSelectBarKind::Command}}) {
    const auto status = MusicSelectRepositoryProjection::loadFolderStatus(
        *session, directory,
        {.scoreFor = scoreFor, .recentScoreImprovements = &improvements});
    assert(status.folderLampCounts[6] == 2);
    assert(status.folderRankCounts[20] == 2);
    assert(status.folderLampCounts[0] == 0);
    assert(status.lamp == 6);
  }
  auto sameMd5 = installed;
  sameMd5.Folder = temporary.path() / "different-sha";
  sameMd5.BmsPath = sameMd5.Folder / "chart.bms";
  sameMd5.SHA256 = std::string(64, 'c');
  assert(session->InsertChartMeta(sameMd5));
  const auto hashStatus = MusicSelectRepositoryProjection::loadFolderStatus(
      *session, {.kind = skin::MusicSelectBarKind::Hash,
                 .tableId = tables.front().id, .tableLevel = "1"},
      {.scoreFor = scoreFor});
  assert(hashStatus.folderLampCounts[6] == 2);
  table.charts.front().sha256.clear();
  assert(session->ReplaceDifficultyTable(table));
  const auto md5Status = MusicSelectRepositoryProjection::loadFolderStatus(
      *session, {.kind = skin::MusicSelectBarKind::Hash,
                 .tableId = tables.front().id, .tableLevel = "1"},
      {.scoreFor = scoreFor});
  assert(md5Status.folderLampCounts[6] == 3);
  assert(session->SetSongReviewFavorite(installedSha, 2));
  const auto commandRecords = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, {.id = {"command:lamp-update:0"},
                 .kind = skin::MusicSelectBarKind::Command}, 1, &improvements);
  assert(commandRecords.size() == 2);
  assert(std::ranges::all_of(commandRecords, [](const auto &record) {
    return record.songReviewFavorite == 2;
  }));
}

void testEmptyCourseGroupAndLevelRemainDistinctFromWholeTable() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto session = charts.OpenSession();
  assert(session);
  const difficulty_table::Chart a{.md5 = std::string(32, 'a'), .title = "A"};
  const difficulty_table::Chart b{.level = "1", .md5 = std::string(32, 'b'),
                                   .title = "B"};
  const difficulty_table::Chart c{.md5 = std::string(32, 'c'), .title = "C"};
  difficulty_table::Document table{
      .name = "Event", .symbol = "", .sourceUrl = "event",
      .charts = {a, b},
      .courses = {{.name = "One", .charts = {a}},
                  {.name = "Two", .charts = {b}},
                  {.name = "Named *3", .groupName = "Named", .charts = {c}}}};
  assert(session->ReplaceDifficultyTable(table));
  const int id = session->SelectDifficultyTables().front().id;
  ChartMetaQuery query{.courseTableId = id};
  assert(session->CountChartMeta(query) == 3);
  query.courseGroupName = "";
  assert(session->CountChartMeta(query) == 2);
  std::vector<ChartMetaRecord> rows;
  session->QueryChartMeta(query, rows);
  assert(rows.size() == 2 && rows.front().meta.MD5 == a.md5 &&
         rows.back().meta.MD5 == b.md5);
  assert(session->FindDifficultyEntryIndex(query, b.md5) == 1);
  assert(session->FindDifficultyEntryIndex(query, c.md5) == -1);
  query.keyword = "Named";
  assert(session->CountChartMeta(query) == 0);
  query.courseGroupName = "Named";
  assert(session->CountChartMeta(query) == 1);

  query = {.tableId = id, .tableLevel = "", .exactTableLevel = true};
  assert(session->CountChartMeta(query) == 1);
  auto counts = session->LoadFolderClearDataByLongNoteMode({}, {}).clearMarkCounts[1];
  assert(!counts.contains(""));
  for (const auto &level : {"", "1"}) {
    assert(counts.at(chart_library::folderKeyForLevel(id, level)).at(-1) == 1);
  }
  MusicSelectRepositoryMetadata metadata;
  metadata.tables.push_back(
      MusicSelectRepositoryProjection::loadTableMetadata(*session, id, 1).value());
  auto projection = MusicSelectRepositoryProjection{}.project({.metadata = &metadata});
  const auto empty = std::ranges::find_if(projection.bars, [](const auto &bar) {
    return bar.kind == skin::MusicSelectBarKind::Hash && bar.tableLevel.empty();
  });
  assert(empty != projection.bars.end() && !empty->title.empty() &&
         empty->title == empty->presentation.title);
}

void testTableStageQueryCountAndRootMetadataReuse() {
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto session = charts.OpenSession();
  assert(session);
  const difficulty_table::Chart a{.md5 = std::string(32, 'a'), .title = "A"};
  const difficulty_table::Chart b{.md5 = std::string(32, 'b'), .title = "B"};
  difficulty_table::Document table{
      .name = "Table", .symbol = "*", .sourceUrl = "fixture", .charts = {a, b}};
  for (int i = 0; i < 100; ++i) {
    table.courses.push_back({.name = std::to_string(i),
                             .groupName = i % 2 ? "" : "First",
                             .charts = {a, b, a}});
  }
  assert(session->ReplaceDifficultyTable(table));
  const auto revision = charts.GetLibraryRevision();
  const auto root = MusicSelectRepositoryProjection::metadataForRevision(
      *session, 0, revision, {});
  assert(root && root->tables.size() == 1);
  {
    std::lock_guard lock(traceMutex);
    tracedStatements.clear();
  }
  const auto same = MusicSelectRepositoryProjection::metadataForRevision(
      *session, 1, revision, root);
  assert(root == same && tracedStatements.empty());
  const auto &info = root->tables.front().info;
  const auto content = MusicSelectRepositoryProjection::loadTableMetadata(
      *session, info.id, 1);
  assert(content && content->courses.size() == 100);
  assert(content->courses[0].info.name == "0");
  assert(content->courses[49].info.name == "98");
  assert(content->courses[50].info.name == "1");
  assert(content->courses.back().info.name == "99");
  for (const auto &course : content->courses) {
    assert(course.stages.size() == 3 && course.stages[0].meta.MD5 == a.md5 &&
           course.stages[1].meta.MD5 == b.md5 && course.stages[2].meta.MD5 == a.md5);
    assert(course.stages[0].unavailable);
  }
  {
    std::lock_guard lock(traceMutex);
    assert(std::ranges::count_if(tracedStatements, [](const auto &sql) {
      return sql.starts_with("SELECT") || sql.starts_with("WITH");
    }) <= 4);
    tracedStatements.clear();
  }
  assert(MusicSelectRepositoryProjection::loadTableMetadata(
      *session, info.id, 1, root.get()));
  assert(!traced("FROM difficulty_tables dt LEFT JOIN difficulty_table_entries"));
  assert(session->DeleteDifficultyTable(info.id));
  const auto fresh = MusicSelectRepositoryProjection::metadataForRevision(
      *session, 1, charts.GetLibraryRevision(), root);
  assert(fresh != root && fresh->tables.empty());
}

void testCourseFallbackLookupUsesHashIndexes() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto database = openDatabase(charts.DatabasePath());
  assert(execute(database.get(),
      "INSERT INTO difficulty_tables(id,name,symbol) VALUES(1,'Large','L'),(2,'Other','O');"
      "WITH RECURSIVE entries(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM entries WHERE n<10000) "
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,md5,title,sort_order) "
      "SELECT 1,'1',printf('%064x',n),printf('%032x',n),'Unrelated',n FROM entries;"
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,md5,title,sort_order) VALUES"
      "(1,'2','sha-only','','Zulu',20000),"
      "(1,'3','','md5-only','Alpha',20000),"
      "(1,'4','sha-only','md5-only','Both',30000),"
      "(1,'3','','md5-only','Repeated label',31000),"
      "(2,'9','sha-only','md5-only','Wrong table',0),"
      "(1,'8','','','Empty hashes',0);"
      "INSERT INTO difficulty_courses(id,table_id,name,course_key) VALUES(1,1,'Course','key');"
      "INSERT INTO difficulty_course_entries(course_id,sha256,md5,sort_order) VALUES"
      "(1,'sha-only','md5-only',0),(1,'sha-only','',1),"
      "(1,'','',2),(1,'missing-sha','missing-md5',3)"));
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  auto session = charts.OpenSession();
  assert(session);
  cancelReadSql = "FROM difficulty_course_entries dce JOIN";
  observedReadVmSteps = 0;
  const auto table = MusicSelectRepositoryProjection::loadTableMetadata(*session, 1, 0);
  cancelReadSql.clear();
  assert(table && table->courses.size() == 1);
  const auto &stages = table->courses.front().stages;
  assert(stages.size() == 4);
  assert(stages[0].meta.Title == "Alpha" && stages[0].difficultyTableLabels == "L3");
  assert(stages[1].meta.Title == "Zulu" && stages[1].difficultyTableLabels == "L2");
  assert(stages[2].meta.Title == "Course chart 3");
  assert(stages[3].meta.Title == "missing-sha");
  assert(std::ranges::all_of(stages, [](const auto &stage) { return stage.unavailable; }));
  std::cout << "Course fallback lookup VM steps: " << observedReadVmSteps << std::endl;
  assert(observedReadVmSteps > 0 && observedReadVmSteps < 5000);
  assert(!traced("CREATE TABLE IF NOT EXISTS difficulty_"));
  assert(!traced("WHERE COALESCE(TRIM(dc.course_key), '') = ''"));

  // A single result lookup should touch only the matching table entries.
  // SHA-256 labels come first, in table order, then any unique MD5 labels.
  bms_parser::ChartMeta meta;
  meta.SHA256 = " SHA-ONLY ";
  meta.MD5 = "md5-only";
  cancelReadSql = "WITH label_keys(";
  observedReadVmSteps = 0;
  assert(session->DifficultyTableLabelsForChart(meta) == "L2 / L4 / O9 / L3");
  assert(observedReadVmSteps > 0 && observedReadVmSteps < 1000);

  // A recap needs table membership and labels even when a chart was removed.
  std::vector<ChartMetaRecord> recap(257);
  recap.front().meta = meta;
  recap.back().meta.SHA256 = "sha-only";
  recap.back().unavailable = true;
  std::set<std::string> matching;
  {
    std::lock_guard lock(traceMutex);
    tracedStatements.clear();
  }
  session->PopulateDifficultyTableLabels(recap, [&](const ChartMetaRecord &record, int tableId,
                                                    const std::string &level) {
    if (tableId == 1 && level == "2") matching.insert(record.meta.SHA256);
  });
  assert(recap.front().difficultyTableLabels == "L2 / L4 / O9 / L3");
  assert(recap.back().difficultyTableLabels == "L2 / L4 / O9");
  assert(matching.size() == 2 && matching.contains("sha-only"));
  {
    std::lock_guard lock(traceMutex);
    assert(std::ranges::count_if(tracedStatements, [](const auto &sql) {
      return sql.find("WITH label_keys(") != std::string::npos;
    }) == 2);
  }

  // Cross a batch boundary and include one chart with neither hash.
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,sha256,md5,title) "
      "SELECT printf('%04d.bms',id),sha256,md5,'Song' "
      "FROM difficulty_table_entries WHERE id <= 257;"
      "INSERT INTO chart_meta(path,sha256,md5,title) VALUES('unknown.bms','','','Unknown')"));
  std::vector<ChartMetaRecord> songs(1);
  songs.front().difficultyTableLabels = "Keep";
  std::stop_source cancelled;
  readCancellation = &cancelled;
  cancelReadAfterRows = 3;
  observedReadRows = 0;
  bool threw = false;
  try {
    session->QueryChartMeta({}, songs, cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  readCancellation = nullptr;
  cancelReadSql.clear();
  assert(threw && observedReadRows == 3 && songs.size() == 1);
  {
    std::lock_guard lock(traceMutex);
    tracedStatements.clear();
  }
  // A writer commits after the first matching row. All pages of this
  // result must retain the old symbol, and the next lookup must see the new one.
  labelRefreshWriter = database.get();
  session->QueryChartMeta({}, songs);
  assert(labelRefreshWriter == nullptr);
  assert(songs.size() == 259 && songs.front().difficultyTableLabels == "Keep");
  for (const auto &song : std::span(songs).subspan(1)) {
    assert(song.difficultyTableLabels == (song.meta.SHA256.empty() ? "" : "L1"));
  }
  {
    std::lock_guard lock(traceMutex);
    assert(std::ranges::count_if(tracedStatements, [](const auto &sql) {
      return sql.starts_with("WITH label_keys(");
    }) == 2);
  }
  assert(session->DifficultyTableLabelsForChart(meta) == "N2 / N4 / O9 / N3");
}

void testDirectoryRecordsIncludeDirectChartsAndRawDescendants() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  auto session = charts.OpenSession();
  assert(session);
  const auto root = temporary.path() / "library";
  auto direct = chartMeta(root);
  assert(session->InsertChartMeta(direct));
  const MusicSelectBar directory{.id = {"folder:" + root.string()},
                                 .kind = skin::MusicSelectBarKind::Folder,
                                 .directoryPath = root};
  auto records = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, directory, 1);
  assert(records.size() == 1);
  assert(records.front().meta.BmsPath == direct.BmsPath);
  MusicSelectRepositoryMetadata directMetadata;
  directMetadata.entries.push_back({.path = fspath_to_path_t(root)});
  const auto directProjection = MusicSelectRepositoryProjection{}.project(
      {.records = records, .metadata = &directMetadata});
  const auto *directFolder = directProjection.find(directory.id);
  assert(directFolder && directFolder->children.size() == 1);
  assert(directFolder->presentation.folderRankCounts[0] == 1);
  const auto *directSong = directProjection.find(directFolder->children.front());
  assert(directSong && directSong->kind == skin::MusicSelectBarKind::Song);
  assert(directSong->chart && directSong->chart->meta.BmsPath == direct.BmsPath);

  auto duplicate = direct;
  duplicate.Folder = root / "nested" / "leaf";
  duplicate.BmsPath = duplicate.Folder / "copy.bms";
  assert(session->InsertChartMeta(duplicate));
  auto immediate = direct;
  immediate.Folder = root / "song";
  immediate.BmsPath = immediate.Folder / "immediate.bms";
  assert(session->InsertChartMeta(immediate));
  auto sibling = direct;
  sibling.Folder = temporary.path() / "library-other";
  sibling.BmsPath = sibling.Folder / "other.bms";
  assert(session->InsertChartMeta(sibling));
  records = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, directory, 1);
  assert(records.size() == 3);
  assert(std::ranges::any_of(records, [&](const auto &record) {
    return record.meta.BmsPath == duplicate.BmsPath;
  }));
  const auto status = MusicSelectRepositoryProjection::loadFolderStatus(
      *session, directory, {});
  assert(status.folderRankCounts[0] == 3);
  MusicSelectRepositoryMetadata metadata;
  metadata.entries.push_back({.path = fspath_to_path_t(root)});
  const auto projection = MusicSelectRepositoryProjection{}.project(
      {.records = records, .metadata = &metadata});
  const auto *folder = projection.find(directory.id);
  assert(folder && folder->children.size() == 1);
  assert(folder->presentation.folderRankCounts[0] == 3);
  assert(projection.find(folder->children.front())->kind ==
         skin::MusicSelectBarKind::Song);

  const auto leafRecords = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, {.kind = skin::MusicSelectBarKind::Folder,
                 .directoryPath = duplicate.Folder}, 1);
  assert(leafRecords.size() == 1);
  assert(leafRecords.front().meta.BmsPath == duplicate.BmsPath);
  MusicSelectRepositoryMetadata leafMetadata;
  leafMetadata.entries.push_back({.path = fspath_to_path_t(duplicate.Folder)});
  const auto leafProjection = MusicSelectRepositoryProjection{}.project(
      {.records = leafRecords, .metadata = &leafMetadata});
  const auto *leafFolder = leafProjection.find(
      {"folder:" + duplicate.Folder.string()});
  assert(leafFolder && leafFolder->children.size() == 1);
  assert(leafFolder->presentation.folderRankCounts[0] == 1);
  const auto *leafSong = leafProjection.find(leafFolder->children.front());
  assert(leafSong && leafSong->kind == skin::MusicSelectBarKind::Song);
  assert(leafSong->chart && leafSong->chart->meta.BmsPath == duplicate.BmsPath);
  assert(MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, {.kind = skin::MusicSelectBarKind::Folder,
                 .directoryPath = root / "empty"}, 1).empty());
}

void testRawExactFolderKeepsNonpreferredDuplicate() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  auto session = charts.OpenSession();
  assert(session);
  auto preferred = chartMeta("/a/song");
  auto duplicate = preferred;
  duplicate.Folder = "/z/song";
  duplicate.BmsPath = duplicate.Folder / "chart.bms";
  assert(session->InsertChartMeta(preferred));
  assert(session->InsertChartMeta(duplicate));

  ChartMetaQuery query;
  std::vector<ChartMetaRecord> records;
  session->QueryChartMeta(query, records);
  assert(records.size() == 1);
  assert(records.front().meta.BmsPath == preferred.BmsPath);
  assert(session->CountChartMeta({}) == 1);
  assert(session->CountAllChartMeta() == 2);
  const auto totals = session->LoadFolderClearDataByLongNoteMode({}, {});
  assert(totals.clearMarkCounts[1].at("all").at(-1) == 1);

  records.clear();
  query.exactFolder = duplicate.Folder;
  session->QueryChartMeta(query, records);
  assert(records.empty());

  query.rawSongData = true;
  session->QueryChartMeta(query, records);
  assert(records.size() == 1);
  assert(records.front().meta.BmsPath == duplicate.BmsPath);
  assert(records.front().meta.SHA256 == preferred.SHA256);
  assert(session->SetSongReviewFavorite(preferred.SHA256, 10));
  auto anotherCopy = duplicate;
  anotherCopy.BmsPath = duplicate.Folder / "copy.bms";
  assert(session->InsertChartMeta(anotherCopy));
  auto sibling = duplicate;
  sibling.BmsPath = duplicate.Folder / "other.bms";
  sibling.SHA256 = std::string(64, 'b');
  assert(session->InsertChartMeta(sibling));
  const auto flags = MusicSelectRepositoryProjection::loadSongReviewFlags(
      *session, duplicate);
  assert(flags.size() == 2 && flags.at(duplicate.SHA256) == 10);
  assert(flags.at(sibling.SHA256) == 0);
}

void testExactFolderQuery() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  const auto chartPath = temporary.path() / "chart.db";
  ChartRepository charts(chartPath);
  assert(charts.EnsureReady());

  {
    Database database = openDatabase(chartPath);
    assert(database);
    assert(execute(
        database.get(),
        "INSERT INTO chart_meta(path,md5,sha256,title,subtitle,genre,artist,"
        "sub_artist,folder,level,source_priority,source_archive_size) VALUES"
        "('library/A/one.bms','md5-one','sha-one','One','','','','',"
        "'library/A',1,0,0),"
        "('library/A/two.bms','md5-two','sha-two','Two','','','','',"
        "'library/A',2,0,0),"
        "('library/A/no-folder.bms','md5-no-folder','sha-no-folder',"
        "'No Folder','','','','','',8,0,0),"
        "('library/A/nested/three.bms','md5-three','sha-three','Three','','',"
        "'','','library/A/nested',3,0,0),"
        "('library/A/nested/no-folder.bms','md5-nested-no-folder',"
        "'sha-nested-no-folder','Nested No Folder','','','','','',9,0,0),"
        "('library/B/four.bms','md5-four','sha-four','Four','','','','',"
        "'library/B',4,0,0),"
        "('packs/pack.zip/A/five.bms','md5-five','sha-five','Five','','',"
        "'','','packs/pack.zip/A',5,0,0),"
        "('packs/pack.zip/A/six.bms','md5-six','sha-six','Six','','','','',"
        "'packs/pack.zip/A',6,0,0),"
        "('packs/pack.zip/A/no-folder.bms','md5-archive-no-folder',"
        "'sha-archive-no-folder','Archive No Folder','','','','','',10,0,0),"
        "('packs/pack.zip/B/seven.bms','md5-seven','sha-seven','Seven','','',"
        "'','','packs/pack.zip/B',7,0,0),"
        "('C:\\library\\A\\windows.bms','md5-windows','sha-windows',"
        "'Windows','','','','','',11,0,0),"
        "('C:\\library\\A\\nested\\deep.bms','md5-windows-nested',"
        "'sha-windows-nested','Windows Nested','','','','','',12,0,0),"
        "('C:\\library\\A\\nested\\stored.bms','md5-windows-stored',"
        "'sha-windows-stored','Windows Stored','','','','',"
        "'C:\\library\\A\\nested',13,0,0)"));
  }

  auto session = charts.OpenSession();
  assert(session.has_value());
  const auto folders = session->SelectChartMetaFolders();
  assert(folders == std::vector<std::filesystem::path>({
                        R"(C:\library\A\nested)",
                        "library/A", "library/A/nested", "library/B",
                        "packs/pack.zip/A", "packs/pack.zip/B"}));
  auto aliased = chartMeta("library/C/../C");
  aliased.BmsPath = "library/C/aliased.bms";
  aliased.MD5 = "md5-aliased";
  aliased.SHA256 = "sha-aliased";
  aliased.Title = "Aliased";
  assert(session->InsertChartMeta(aliased));
  auto trailing = chartMeta("library/C/");
  trailing.BmsPath = "library/C/trailing.bms";
  trailing.MD5 = "md5-trailing";
  trailing.SHA256 = "sha-trailing";
  trailing.Title = "Trailing";
  assert(session->InsertChartMeta(trailing));
  const auto queryPaths = [&](const ChartMetaQuery &query) {
    std::vector<ChartMetaRecord> records;
    session->QueryChartMeta(query, records);
    std::vector<std::string> paths;
    paths.reserve(records.size());
    for (const auto &record : records) {
      paths.push_back(
          chart_storage_identity::StoredPathText(record.meta.BmsPath));
    }
    return paths;
  };

  ChartMetaQuery query;
  query.exactFolder = std::filesystem::path("library/A");
  assert(queryPaths(query) ==
         std::vector<std::string>({"library/A/no-folder.bms",
                                   "library/A/one.bms",
                                   "library/A/two.bms"}));
  assert(session->CountChartMeta(query) == 3);
  assert(session->FindChartMetaIndex(query, "library/A/no-folder.bms") == 0);
  assert(session->FindChartMetaIndex(query, "library/A/one.bms") == 1);
  assert(session->FindChartMetaIndex(query, "library/A/two.bms") == 2);
  assert(session->FindChartMetaIndex(query,
                                     "library/A/nested/three.bms") == -1);
  assert(session->FindChartMetaIndex(
             query, "library/A/nested/no-folder.bms") == -1);

  query.limit = 1;
  query.offset = 1;
  assert(queryPaths(query) ==
         std::vector<std::string>({"library/A/one.bms"}));
  assert(session->CountChartMeta(query) == 3);

  query = {};
  query.exactFolder = std::filesystem::path("library/A/nested");
  assert(queryPaths(query) ==
         std::vector<std::string>({"library/A/nested/no-folder.bms",
                                   "library/A/nested/three.bms"}));
  assert(session->CountChartMeta(query) == 2);

  query = {};
  query.exactFolder = std::filesystem::path("packs/pack.zip/A");
  assert(queryPaths(query) ==
         std::vector<std::string>({"packs/pack.zip/A/no-folder.bms",
                                   "packs/pack.zip/A/five.bms",
                                   "packs/pack.zip/A/six.bms"}));
  assert(session->CountChartMeta(query) == 3);
  assert(session->FindChartMetaIndex(query,
                                     "packs/pack.zip/B/seven.bms") == -1);

  query.sortCriterion = ChartRecordSortCriterion::Title;
  query.sortDirection = ChartRecordSortDirection::Descending;
  assert(queryPaths(query) ==
         std::vector<std::string>({"packs/pack.zip/A/six.bms",
                                   "packs/pack.zip/A/five.bms",
                                   "packs/pack.zip/A/no-folder.bms"}));
  assert(session->FindChartMetaIndex(query,
                                     "packs/pack.zip/A/five.bms") == 1);

  query = {};
  query.exactFolder = std::filesystem::path(R"(C:\library\A)");
  assert(queryPaths(query) ==
         std::vector<std::string>({R"(C:\library\A\windows.bms)"}));
  assert(session->CountChartMeta(query) == 1);
  assert(session->FindChartMetaIndex(
             query, std::filesystem::path(R"(C:\library\A\windows.bms)")) ==
         0);
  assert(session->FindChartMetaIndex(
             query,
             std::filesystem::path(R"(C:\library\A\nested\deep.bms)")) ==
         -1);

  query = {};
  query.exactFolder = std::filesystem::path("library/C");
  assert(queryPaths(query) ==
         std::vector<std::string>({"library/C/aliased.bms",
                                   "library/C/trailing.bms"}));
  assert(session->CountChartMeta(query) == 2);

  query = {};
  query.parentFolder = std::filesystem::path("library");
  auto parentPaths = queryPaths(query);
  std::ranges::sort(parentPaths);
  assert(parentPaths == std::vector<std::string>({
      "library/A/no-folder.bms", "library/A/one.bms", "library/A/two.bms",
      "library/B/four.bms", "library/C/aliased.bms", "library/C/trailing.bms"}));
  assert(session->CountChartMeta(query) == 6);
  assert(session->FindChartMetaIndex(query, "library/A/nested/three.bms") == -1);

  MusicSelectRepositoryMetadata metadata;
  metadata.entries.push_back({.path = fspath_to_path_t("library")});
  MusicSelectBarManager bars(MusicSelectRepositoryProjection{}.projectRoot(
      metadata, {}, 1));
  const auto before = bars.snapshot();
  const auto folder = *std::ranges::find(before.rows, MusicSelectBarId{"folder:library"},
                                        &MusicSelectBar::id);
  assert(!folder.childrenLoaded);
  const auto status = MusicSelectRepositoryProjection::loadFolderStatus(
      *session, folder, {});
  bars.installFolderStatus(folder.id, status);
  assert(bars.select(folder.id));
  const auto after = bars.snapshot();
  assert(!after.rows[after.selectedIndex].childrenLoaded);
  assert(after.rows[after.selectedIndex].presentation.folderRankCounts[0] == 8);
  const auto values = projectMusicSelectProperties(AppSettings{}, after, {});
  assert(values.integers.at(300) == 8);
  assert(values.integers.at(320) == 8);
  assert(values.integers.at(326) == 0);
  const auto flattened = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, folder, 1);
  assert(flattened.size() == 8);
  assert(std::ranges::any_of(flattened, [](const auto &record) {
    return record.meta.BmsPath == "library/A/nested/three.bms";
  }));
  const auto flatProjection = MusicSelectRepositoryProjection{}.project(
      {.records = flattened, .metadata = &metadata});
  const auto *flatFolder = flatProjection.find(folder.id);
  assert(flatFolder && flatFolder->children.size() == 8);
  assert(std::ranges::all_of(flatFolder->children, [&](const auto &id) {
    return flatProjection.find(id)->kind == skin::MusicSelectBarKind::Song;
  }));

  query.parentFolder = std::filesystem::path("packs/pack.zip/");
  parentPaths = queryPaths(query);
  std::ranges::sort(parentPaths);
  assert(parentPaths == std::vector<std::string>({
      "packs/pack.zip/A/five.bms", "packs/pack.zip/A/no-folder.bms",
      "packs/pack.zip/A/six.bms", "packs/pack.zip/B/seven.bms"}));

  query.parentFolder = std::filesystem::path(R"(C:\library\A)");
  assert(queryPaths(query) == std::vector<std::string>({
      R"(C:\library\A\nested\deep.bms)",
      R"(C:\library\A\nested\stored.bms)"}));

  query = {};
  query.recursiveFolder = std::filesystem::path("library/A/");
  assert(queryPaths(query).size() == 5);
  assert(session->CountChartMeta(query) == 5);
  assert(session->FindChartMetaIndex(query, "library/B/four.bms") == -1);
  query.recursiveFolder = std::filesystem::path("library/A/nest");
  assert(queryPaths(query).empty());
  query.recursiveFolder = std::filesystem::path("packs/pack.zip/");
  assert(queryPaths(query).size() == 4);
  query.recursiveFolder = std::filesystem::path(R"(C:\library\A)");
  assert(queryPaths(query).size() == 3);
  query.recursiveFolder = std::filesystem::path("/");
  assert(queryPaths(query).empty());

  const auto categoryRecords = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, {.kind = skin::MusicSelectBarKind::Folder,
                 .directoryPath = "packs"}, 1);
  assert(categoryRecords.size() == 4);

  assert(session->HasChartMetaForParentFolder("library"));
  const auto probeSql = tracedStatementStartingWith("SELECT 1 FROM chart_meta cm");
  assert(!probeSql.empty());
  assert(probeSql.find("ORDER BY") == std::string::npos);
  assert(probeSql.find("JOIN") == std::string::npos);
  assert(probeSql.find("LIMIT 1") != std::string::npos);

  assert(!traced("chart_normalize_stored_folder(cm.folder)"));
  assert(traced("cm.folder = @exact_folder"));

  Database database = openDatabase(chartPath);
  assert(database);
  const auto probePlan = repository_test::explainPlan(database.get(), probeSql);
  assert(repository_test::planContains(probePlan, "idx_chart_meta_folder"));
  assert(!repository_test::planContains(probePlan, "SCAN cm"));
  assert(!repository_test::planContains(probePlan, "TEMP B-TREE"));
  const std::string countSql = tracedStatementContaining(
      "SELECT COUNT(*) FROM chart_meta cm WHERE 1 = 1 AND (cm.folder = "
      "@exact_folder");
  assert(!countSql.empty());
  const auto plan = repository_test::explainPlan(database.get(), countSql);
  assert(repository_test::planContains(plan, "MULTI-INDEX OR"));
  assert(repository_test::planContains(plan, "idx_chart_meta_folder"));
  assert(!repository_test::planContains(plan, "SCAN cm"));
  const auto parentCountSql = tracedStatementContaining(
      "SELECT COUNT(*) FROM chart_meta cm WHERE 1 = 1 AND ((cm.folder >= ");
  assert(!parentCountSql.empty());
  const auto parentPlan = repository_test::explainPlan(database.get(), parentCountSql);
  assert(repository_test::planContains(parentPlan, "idx_chart_meta_folder"));
  assert(!repository_test::planContains(parentPlan, "SCAN cm"));
  const auto recursiveCountSql = tracedStatementContaining(
      "SELECT COUNT(*) FROM chart_meta cm WHERE 1 = 1 AND (cm.folder = "
      "@recursive_folder");
  assert(!recursiveCountSql.empty());
  const auto recursivePlan = repository_test::explainPlan(database.get(), recursiveCountSql);
  assert(repository_test::planContains(recursivePlan, "idx_chart_meta_folder"));
  assert(!repository_test::planContains(recursivePlan, "SCAN cm"));
}

void testStreamingSelectionMatchesRawRowsWithNarrowPayload() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto database = openDatabase(charts.DatabasePath());
  assert(database);
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,md5,sha256,title) VALUES "
      "('library/A/z.bms','library/A','duplicate','same','alpha'),"
      "('library/A/a.bms','library/A','duplicate','same','ALPHA'),"
      "('library/A/empty.bms','','md5-only','','Beta'),"
      "('library/A/null.bms',NULL,'','',NULL),"
      "('library/A/nested/chart.bms','library/A/nested','deep','deep','gamma'),"
      "('library/A/nested/leaf/chart.bms',NULL,'leaf','leaf','delta'),"
      "('library/AB/chart.bms','library/AB','sibling','sibling','outside'),"
      "('C:\\library\\A\\own.bms','C:\\library\\A','win','win','alpha'),"
      "('C:\\library\\A\\empty.bms','','win-empty','win-empty','Beta'),"
      "('C:\\library\\A\\nested\\null.bms',NULL,'win-null','win-null','gamma'),"
      "('C:\\library\\A\\nested\\stored.bms','C:\\library\\A\\nested',"
      "'win-stored','win-stored','delta'),"
      "('C:\\library\\AB\\chart.bms','C:\\library\\AB','other','other','outside'),"
      "('/absolute/song.bms','/absolute','absolute','absolute','absolute')"));
  assert(execute(database.get(),
      "UPDATE chart_meta SET artist='Artist', difficulty=4, level=12.5, "
      "keys=14, player=2, total_notes=901, total_scratch_notes=23, "
      "total_backspin_notes=17, total_long_notes=41, ln_mode=3, "
      "min_bpm=87.25, max_bpm=231.5, length=5123456789, "
      "has_bpm_stop=1, has_scroll_change=1, subtitle='Subtitle', genre='Genre', "
      "sub_artist='Sub artist', stage_file='stage.png', banner='banner.png', "
      "back_bmp='back.png', preview='preview.ogg', bpm=150, "
      "total=200, has_total=1, rank=1, has_document=1, has_bga=1, "
      "has_random_sequence=1, total_landmine_notes=11, most_prevalent_bpm=155, "
      "add_date=1234"));
  assert(execute(database.get(),
      "UPDATE chart_meta SET artist=NULL, difficulty=NULL, level=NULL, "
      "keys=NULL, total_notes=NULL, total_scratch_notes=NULL, "
      "total_backspin_notes=NULL, total_long_notes=NULL, ln_mode=0, "
      "min_bpm=NULL, max_bpm=NULL, length=NULL, has_bpm_stop=0, "
      "has_scroll_change=0 WHERE path='library/A/null.bms'"));
  assert(execute(database.get(),
      "INSERT INTO review(sha256,favorite) VALUES('same',7)"));
  auto session = charts.OpenSession();
  assert(session);
  for (const auto &folder : std::vector<std::filesystem::path>{
           "library/A", "library/A/", "library/A/nest", "library/A/nested", "absent",
           R"(C:\library\A)", "C:/library/A/", "", "/"}) {
    ChartMetaQuery query;
    query.recursiveFolder = folder;
    query.rawSongData = true;
    std::vector<ChartMetaRecord> expected;
    session->QueryChartMeta(query, expected);
    std::size_t visited = 0;
    std::vector<std::filesystem::path> paths;
    session->VisitChartMetaSelection(folder, [&](const ChartMetaRecord &record) {
      assert(visited < expected.size());
      const auto &rich = expected[visited++];
      paths.push_back(record.meta.BmsPath);
      assert(record.meta.BmsPath == rich.meta.BmsPath);
      assert(record.meta.SHA256 == rich.meta.SHA256);
      assert(record.meta.MD5 == rich.meta.MD5);
      assert(record.meta.Title == rich.meta.Title);
      assert(record.meta.Artist == rich.meta.Artist);
      assert(record.meta.Difficulty == rich.meta.Difficulty);
      assert(record.meta.PlayLevel == rich.meta.PlayLevel);
      assert(record.meta.KeyMode == rich.meta.KeyMode);
      assert(record.meta.IsDP == rich.meta.IsDP);
      assert(record.meta.TotalNotes == rich.meta.TotalNotes);
      assert(record.meta.TotalScratchNotes == rich.meta.TotalScratchNotes);
      assert(record.meta.TotalBackSpinNotes == rich.meta.TotalBackSpinNotes);
      assert(record.meta.TotalLongNotes == rich.meta.TotalLongNotes);
      assert(record.meta.LnMode == rich.meta.LnMode);
      assert(record.meta.MinBpm == rich.meta.MinBpm);
      assert(record.meta.MaxBpm == rich.meta.MaxBpm);
      assert(record.meta.PlayLength == rich.meta.PlayLength);
      assert(record.songReviewFavorite == rich.songReviewFavorite);
      assert(record.hasScrollChange == rich.hasScrollChange);
      assert(record.hasBpmStop == rich.hasBpmStop);
      assert(record.meta.Folder.empty());
      assert(record.meta.SubTitle.empty());
      assert(record.meta.SubArtist.empty());
      assert(record.meta.Genre.empty());
      assert(record.meta.StageFile.empty());
      assert(record.meta.Banner.empty());
      assert(record.meta.BackBmp.empty());
      assert(record.meta.Preview.empty());
      assert(record.meta.Bpm == 0 && record.meta.MostPrevalentBpm == 0);
      assert(record.meta.Total == 100 && !record.meta.HasTotal);
      assert(record.meta.Rank == 2 && record.meta.Player == 1);
      assert(record.meta.TotalLandmineNotes == 0);
      assert(record.meta.RandomValues.empty());
      assert(record.addDateSeconds == 0 && !record.hasDocument && !record.hasBga);
      assert(!record.hasRandomSequence && !record.favorite);
      assert(record.difficultyTableLabels.empty());
      assert(record.downloadUrl.empty() && record.appendDownloadUrl.empty());
      assert(!record.originalMd5s && !record.unavailable && !record.solidArchive);
    });
    assert(visited == expected.size());
    if (folder == "library/A") {
      assert(paths == std::vector<std::filesystem::path>({
          "library/A/null.bms", "library/A/a.bms", "library/A/z.bms",
          "library/A/empty.bms", "library/A/nested/leaf/chart.bms",
          "library/A/nested/chart.bms"}));
      assert(expected[1].songReviewFavorite == 7);
      assert(expected[3].meta.SHA256.empty() && expected[3].meta.MD5 == "md5-only");
    }
    if (folder == R"(C:\library\A)") assert(visited == 4);
    if (folder.empty() || folder == "/") assert(visited == 1);
  }
  for (const auto *column : {"stage_file", "banner", "back_bmp", "preview",
                            "subtitle", "genre", "sub_artist", "bpm",
                            "total_landmine_notes", "has_document", "has_bga"}) {
    deniedChartReadColumn = column;
    int visited = 0;
    session->VisitChartMetaSelection("library/A", [&](const ChartMetaRecord &) {
      ++visited;
    });
    assert(visited == 6);
  }
  deniedChartReadColumn.clear();
}

void testOwnOrImmediateChildFolderProbe() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto database = openDatabase(charts.DatabasePath());
  assert(database);
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,md5,sha256) "
      "SELECT column1,column2,'','' FROM (VALUES "
      "('own/chart.bms','own'),('nested/song/chart.bms','nested/song'),"
      "('deeper/song/leaf/chart.bms','deeper/song/leaf'),"
      "('empty-own/chart.bms',''),('null-own/chart.bms',NULL),"
      "('empty-child/song/chart.bms',''),('null-child/song/chart.bms',NULL),"
      "('empty-deep/song/leaf/chart.bms',''),"
      "('null-deep/song/leaf/chart.bms',NULL),"
      "('C:\\own\\chart.bms','C:\\own'),"
      "('C:\\nested\\song\\chart.bms','C:\\nested\\song'),"
      "('C:\\deeper\\song\\leaf\\chart.bms','C:\\deeper\\song\\leaf'),"
      "('C:\\empty-own\\chart.bms',''),('C:\\null-own\\chart.bms',NULL),"
      "('C:\\empty-child\\song\\chart.bms',''),"
      "('C:\\null-child\\song\\chart.bms',NULL),"
      "('C:\\empty-deep\\song\\leaf\\chart.bms',''),"
      "('C:\\null-deep\\song\\leaf\\chart.bms',NULL))"));
  auto session = charts.OpenSession();
  assert(session);
  for (const auto *folder : {"own", "own/", "nested", "empty-own", "null-own",
                            "empty-child", "null-child", R"(C:\own)",
                            R"(C:\nested)", R"(C:\empty-own)", R"(C:\null-own)",
                            R"(C:\empty-child)", R"(C:\null-child)"}) {
    assert(session->HasChartMetaForFolderOrParentFolder(folder));
  }
  for (const auto *folder : {"absent", "ow", "deeper", "empty-deep", "null-deep",
                            R"(C:\deeper)", R"(C:\empty-deep)", R"(C:\null-deep)"}) {
    assert(!session->HasChartMetaForFolderOrParentFolder(folder));
  }
  assert(!session->HasChartMetaForParentFolder("own"));
  assert(session->HasChartMetaForParentFolder("nested"));
  const auto sql = tracedStatementContaining("@exact_folder");
  assert(!sql.empty() && sql.find("LIMIT 1") != std::string::npos);
  assert(sql.find("ORDER BY") == std::string::npos);
  assert(sql.find("JOIN") == std::string::npos);
  const auto plan = repository_test::explainPlan(database.get(), sql);
  assert(repository_test::planContains(plan, "idx_chart_meta_folder"));
  assert(!repository_test::planContains(plan, "SCAN cm"));
  std::stop_source cancelled;
  cancelled.request_stop();
  bool threw = false;
  try {
    (void)session->HasChartMetaForFolderOrParentFolder("own", cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw);
  assert(session->HasChartMetaForFolderOrParentFolder("own"));
}

void testStreamingSelectionFailuresThrowAndReleaseStatement() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto session = charts.OpenSession();
  assert(session);
  auto meta = chartMeta(temporary.path());
  assert(session->InsertChartMeta(meta));
  for (const bool cancellable : {false, true}) {
    std::stop_source cancellation;
    const auto stop = cancellable ? cancellation.get_token() : std::stop_token{};
    for (const bool prepareFailure : {true, false}) {
      deniedChartReadColumn = prepareFailure ? "title" : "";
      interruptSelectionRead = !prepareFailure;
      bool threw = false;
      int visited = 0;
      try {
        session->VisitChartMetaSelection(temporary.path(),
            [&](const ChartMetaRecord &) { ++visited; }, stop);
      } catch (const std::runtime_error &) {
        threw = true;
      }
      assert(threw && visited == 0);
      deniedChartReadColumn.clear();
      interruptSelectionRead = false;
    }
  }
  bool threw = false;
  try {
    session->VisitChartMetaSelection(temporary.path(), [](const ChartMetaRecord &) {
      throw std::logic_error("visitor failed");
    });
  } catch (const std::logic_error &) {
    threw = true;
  }
  assert(threw);
  int visited = 0;
  session->VisitChartMetaSelection(temporary.path(),
      [&](const ChartMetaRecord &) { ++visited; });
  assert(visited == 1);
}

void testFolderProbeAndCancelledReadsDoNotPoisonSession() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  // More rows than the 1,000-step probe budget still expose a full scan;
  // cancellation only needs rows beyond the three-row interruption point.
  {
    auto database = openDatabase(charts.DatabasePath());
    assert(execute(database.get(),
        "WITH RECURSIVE rows(value) AS (SELECT 1 UNION ALL "
        "SELECT value + 1 FROM rows WHERE value < 2048) "
        "INSERT INTO chart_meta(path,folder,md5,sha256,title) "
        "SELECT 'library/song/' || value || '.bms', 'library/song', "
        "printf('%032d', 0), printf('%064d', 0), "
        "printf('%06d', 2048-value) FROM rows"));
  }
  auto session = charts.OpenSession();
  assert(session);
  assert(session->HasChartMetaForParentFolder("library"));
  assert(observedProbeVmSteps > 0 && observedProbeVmSteps < 1000);
  assert(!session->HasChartMetaForParentFolder("absent"));
  assert(session->HasChartMetaForFolderOrParentFolder("library/song"));
  assert(observedProbeVmSteps > 0 && observedProbeVmSteps < 1000);
  assert(session->HasChartMetaForFolderOrParentFolder("library"));
  assert(observedProbeVmSteps > 0 && observedProbeVmSteps < 1000);

  std::stop_source cancelled;
  readCancellation = &cancelled;
  cancelReadSql = "@recursive_folder";
  cancelReadAfterRows = 0;
  observedReadRows = 0;
  {
    std::lock_guard lock(traceMutex);
    tracedStatements.clear();
  }
  bool threw = false;
  try {
    (void)MusicSelectRepositoryProjection::loadDirectoryRecords(
        *session, {.kind = skin::MusicSelectBarKind::Folder,
                   .directoryPath = "library"}, 1, nullptr,
        cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw && cancelled.stop_requested());
  assert(traced("@recursive_folder"));

  for (const int rowLimit : {0, 3}) {
    cancelled = std::stop_source{};
    cancelReadAfterRows = rowLimit;
    observedReadRows = 0;
    observedReadVmSteps = 0;
    int visited = 0;
    threw = false;
    try {
      session->VisitChartMetaSelection("library",
          [&](const ChartMetaRecord &) { ++visited; }, cancelled.get_token());
    } catch (const std::runtime_error &) {
      threw = true;
    }
    assert(threw && cancelled.stop_requested());
    assert(observedReadRows == rowLimit);
    assert(visited == (rowLimit == 0 ? 0 : rowLimit - 1));
    if (rowLimit == 0) assert(observedReadVmSteps < 1000);
  }
  readCancellation = nullptr;
  cancelled = std::stop_source{};
  int visited = 0;
  threw = false;
  try {
    session->VisitChartMetaSelection("library", [&](const ChartMetaRecord &) {
      if (++visited == 3) cancelled.request_stop();
    }, cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw && visited == 3);
  visited = 0;
  threw = false;
  try {
    session->VisitChartMetaSelection("library",
        [&](const ChartMetaRecord &) { ++visited; }, cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw && visited == 0);
  session->VisitChartMetaSelection("library",
      [&](const ChartMetaRecord &) { ++visited; });
  assert(visited == 2048);
  readCancellation = &cancelled;

  ChartMetaQuery query;
  query.recursiveFolder = "library";
  query.rawSongData = true;
  std::vector<ChartMetaRecord> records;
  for (const int rowLimit : {0, 3}) {
    cancelled = std::stop_source{};
    cancelReadSql = "@recursive_folder";
    cancelReadAfterRows = rowLimit;
    observedReadRows = 0;
    observedReadVmSteps = 0;
    threw = false;
    try {
      session->QueryChartMeta(query, records, cancelled.get_token());
    } catch (const std::runtime_error &) {
      threw = true;
    }
    assert(threw && cancelled.stop_requested());
    assert(records.empty());
    assert(observedReadRows == rowLimit);
    if (rowLimit == 0) assert(observedReadVmSteps < 1000);
    readCancellation = nullptr;
    query.limit = 1;
    session->QueryChartMeta(query, records);
    assert(records.size() == 1);
    records.clear();
    query.limit = 0;
    readCancellation = &cancelled;
  }
  cancelled = std::stop_source{};
  cancelReadSql = "WHERE cm.sha256 = ?";
  cancelReadAfterRows = 3;
  observedReadRows = 0;
  threw = false;
  try {
    (void)session->SelectChartMetaByHash(std::string(64, '0'), {},
                                         cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw && observedReadRows == 3);

  cancelled = std::stop_source{};
  cancelReadSql = "WHERE cm.path IN (";
  cancelReadAfterRows = 1;
  observedReadRows = 0;
  const std::vector<std::filesystem::path> paths{
      "library/song/1.bms", "library/song/2.bms"};
  threw = false;
  try {
    (void)session->SelectChartMetaByPaths(paths, cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw && observedReadRows == 1);
  readCancellation = nullptr;
  cancelReadSql.clear();
  assert(session->SelectChartMetaByPaths(paths).records.size() == 2);
  assert(session->HasChartMetaForParentFolder("library"));
  assert(session->CountAllChartMeta() == 2048);
}

void testChartMigrationCompatibilityMatrix() {
  constexpr std::string_view lowerMd5 =
      "abcdefabcdefabcdefabcdefabcdefab";
  constexpr std::string_view lowerSha =
      "abcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdefabcdefabcd";
  std::string upperMd5(lowerMd5);
  std::string upperSha(lowerSha);
  std::ranges::transform(upperMd5, upperMd5.begin(), [](unsigned char value) {
    return static_cast<char>(std::toupper(value));
  });
  std::ranges::transform(upperSha, upperSha.begin(), [](unsigned char value) {
    return static_cast<char>(std::toupper(value));
  });

  TempDirectory temporary;
  for (const int inputVersion : {0, 1, 2, 3, 4, 5, 6, 7}) {
    const auto path =
        temporary.path() / ("migration-v" + std::to_string(inputVersion) +
                            ".db");
    {
      ChartRepository baseline(path);
      assert(baseline.EnsureReady());
    }
    {
      Database database = openDatabase(path);
      assert(database);
      assert(execute(database.get(),
                     "ALTER TABLE chart_meta DROP COLUMN add_date;"
                     "ALTER TABLE chart_meta DROP COLUMN total_landmine_notes;"
                     "ALTER TABLE chart_meta DROP COLUMN has_random_sequence;"
                     "ALTER TABLE chart_meta DROP COLUMN most_prevalent_bpm"));
      if (inputVersion <= 5) {
        assert(execute(database.get(),
                       "ALTER TABLE chart_meta DROP COLUMN has_bpm_stop;"
                       "ALTER TABLE chart_meta DROP COLUMN has_scroll_change"));
      }
      const std::string favoriteMd5 =
          inputVersion <= 1 ? upperMd5 : std::string(lowerMd5);
      const std::string favoriteSha =
          inputVersion <= 1 ? upperSha : std::string(lowerSha);
      assert(execute(
          database.get(),
          "INSERT INTO chart_meta("
          "path,md5,sha256,title,subtitle,genre,artist,sub_artist,"
          "folder,stage_file,banner,back_bmp,preview,level,"
          "difficulty,total,has_total,bpm,max_bpm,min_bpm,length,"
          "rank,player,keys,total_notes,total_long_notes,"
          "total_scratch_notes,total_backspin_notes,ln_mode,"
          "source_priority,source_archive_size) VALUES("
          "'migration.bms','" +
              std::string(lowerMd5) + "','" + std::string(lowerSha) +
              "','Migration','Sub','Genre','Artist','Sub Artist',"
              "'folder','','','','',12,3,234,1,180,200,120,90,2,1,"
              "7,1000,20,5,2,1,0,0);"
              "INSERT INTO chart_favorites("
              "chart_path,chart_md5,chart_sha256) VALUES("
              "'migration.bms','" +
              favoriteMd5 + "','" + favoriteSha + "');"
              "PRAGMA user_version=" + std::to_string(inputVersion)));
      if (inputVersion >= 5) {
        assert(execute(database.get(),
                       "INSERT INTO review(sha256, favorite) VALUES('" +
                           std::string(lowerSha) + "', 2)"));
      }
    }

    ChartRepository migrated(path);
    assert(migrated.EnsureReady());
    Database database = openDatabase(path);
    assert(database);
    assert(queryInt(database.get(), "PRAGMA user_version") == kExpectedChartSchemaVersion);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM chart_meta") == 0);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM chart_favorites") == 1);
    assert(queryString(database.get(),
                       "SELECT chart_md5 FROM chart_favorites") == lowerMd5);
    assert(queryString(database.get(),
                       "SELECT chart_sha256 FROM chart_favorites") ==
           lowerSha);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM review") == 1);
    const std::string reviewFavoriteQuery =
        "SELECT favorite FROM review WHERE sha256='" +
        std::string(lowerSha) + "'";
    assert(queryInt(database.get(), reviewFavoriteQuery.c_str()) == 2);
    const bool rebuildTableExists =
        queryInt(database.get(),
                 "SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND "
                 "name='chart_meta_rebuild_state'") == 1;
    const bool rebuildRowExists =
        rebuildTableExists &&
        queryInt(database.get(),
                 "SELECT COUNT(*) FROM chart_meta_rebuild_state WHERE id=1") ==
            1;
    const int rebuildRequired =
        rebuildRowExists
            ? queryInt(database.get(),
                       "SELECT required FROM chart_meta_rebuild_state "
                       "WHERE id=1")
            : 0;
    assert(rebuildRowExists && rebuildRequired == 1);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM pragma_table_info('chart_meta') "
                    "WHERE name IN ('has_bpm_stop', "
                    "'has_scroll_change')") == 2);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM pragma_table_info('folder') "
                    "WHERE name IN ('path', 'date', 'adddate')") == 3);
  }
}

void testJudgeRankMetadataMigrationRequestsReparse() {
  TempDirectory temporary;
  const auto path = temporary.path() / "judge-rank-migration.db";
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    auto meta = chartMeta(temporary.path());
    assert(session && session->InsertChartMeta(meta));
  }
  {
    auto database = openDatabase(path);
    if (queryInt(database.get(), "SELECT COUNT(*) FROM "
                 "pragma_table_info('chart_meta') WHERE name='rank_type'") != 0) {
      assert(execute(database.get(), "ALTER TABLE chart_meta DROP COLUMN rank_type"));
    }
    assert(execute(database.get(), "PRAGMA user_version=11"));
  }
  ChartRepository repository(path);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session && session->CountAllChartMeta() == 0);
  auto database = openDatabase(path);
  assert(queryInt(database.get(),
                  "SELECT required FROM chart_meta_rebuild_state WHERE id=1") == 1);
}

void testJudgeRankMigrationPreservesAddedDatesAcrossResumedScan() {
  TempDirectory temporary;
  const auto path = temporary.path() / "judge-rank-added-dates.db";
  auto loose = chartMeta(temporary.path());
  loose.Title = "Loose";
  auto archived = loose;
  archived.BmsPath = temporary.path() / "pack.zip" / "chart.bms";
  archived.Folder = temporary.path() / "pack.zip";
  archived.Title = "Archived";
  const std::array folders{ChartFolderScanNode{
      .path = temporary.path(), .dateSeconds = 1000, .containsBms = true}};
  const std::array roots{temporary.path()};
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session);
    auto batch = session->BeginScanBatch();
    assert(batch && batch->UpsertChart(loose, std::nullopt));
    assert(batch->UpsertChart(archived, ChartSourcePreference{1, 4096}));
    assert(batch->SynchronizeFolders(folders, roots));
    assert(batch->Commit());
  }
  {
    auto database = openDatabase(path);
    assert(execute(database.get(),
        "UPDATE chart_meta SET add_date=CASE title WHEN 'Loose' THEN 123456 "
        "ELSE 234567 END; UPDATE folder SET adddate=345678; "
        "ALTER TABLE chart_meta DROP COLUMN rank_type; PRAGMA user_version=11"));
  }
  // A failed migration must retain both the dates and the metadata that can
  // supply them when the next open retries the rank rebuild.
  {
    ChartRepository repository(path);
    std::atomic<int> connections{0};
    ScopedConnectionObserver observer(connections, nullptr, 1);
    assert(!repository.EnsureReady());
  }
  {
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "PRAGMA user_version") == 11);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM chart_meta") == 2);
    assert(queryInt(database.get(),
                    "SELECT add_date FROM chart_meta WHERE title='Loose'") == 123456);
    assert(queryInt(database.get(), "SELECT adddate FROM folder") == 345678);
  }
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 0);
    loose.Rank = 80;
    loose.RankType = bms_parser::JudgeRankType::DefExRank;
    auto cancelled = session->BeginScanBatch();
    assert(cancelled && cancelled->UpsertChart(loose, std::nullopt));
    cancelled.reset();
    assert(session->CountAllChartMeta() == 0);
    auto batch = session->BeginScanBatch();
    assert(batch && batch->UpsertChart(loose, std::nullopt));
    assert(batch->SynchronizeFolders(folders, roots));
    assert(batch->Commit());
    std::vector<ChartMetaRecord> records;
    session->QueryChartMeta({}, records);
    assert(records.size() == 1);
    assert(records.front().addDateSeconds == 123456);
    assert(records.front().meta.RankType == bms_parser::JudgeRankType::DefExRank);
    assert(records.front().meta.Rank == 80);
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "SELECT adddate FROM folder") == 345678);
    assert(queryInt(database.get(),
                    "SELECT required FROM chart_meta_rebuild_state WHERE id=1") == 1);
  }
  // Resume in a fresh connection, including an archive replacement and a
  // genuinely new chart which must receive the current scan's added date.
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session);
    auto batch = session->BeginScanBatch();
    assert(batch && batch->DeleteChartsInArchive(temporary.path() / "pack.zip"));
    assert(batch->UpsertChart(archived, ChartSourcePreference{1, 4096}));
    auto fresh = loose;
    fresh.BmsPath = temporary.path() / "new.bms";
    fresh.Title = "New";
    assert(batch->UpsertChart(fresh, std::nullopt));
    assert(batch->Commit());
    // Archive resume can discard a previously committed prefix before parsing
    // it again. Its original date must survive until the rebuild finishes.
    auto restarted = session->BeginScanBatch();
    assert(restarted && restarted->DeleteChartsInArchive(temporary.path() / "pack.zip"));
    assert(restarted->UpsertChart(archived, ChartSourcePreference{1, 4096}));
    assert(restarted->Commit());
    assert(session->ClearChartMetadataRebuildRequired());
    auto database = openDatabase(path);
    assert(queryInt(database.get(),
                    "SELECT add_date FROM chart_meta WHERE title='Loose'") == 123456);
    assert(queryInt(database.get(),
                    "SELECT add_date FROM chart_meta WHERE title='Archived'") == 234567);
    assert(queryInt(database.get(),
                    "SELECT add_date FROM chart_meta WHERE title='New'") > 345678);
    assert(queryInt(database.get(), "SELECT adddate FROM folder") == 345678);
    assert(queryInt(database.get(), "PRAGMA user_version") == kExpectedChartSchemaVersion);
  }
}

void testBmsonMigrationPreservesLibrary() {
  TempDirectory temporary;
  const auto path = temporary.path() / "bmson-migration.db";
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    auto meta = chartMeta(temporary.path());
    assert(session && session->InsertChartMeta(meta));
  }
  {
    auto db = openDatabase(path);
    assert(execute(db.get(),
        "ALTER TABLE chart_meta DROP COLUMN total_is_relative;"
        "ALTER TABLE archive_scan_cache DROP COLUMN recognition_version;"
        "INSERT INTO archive_scan_cache(path,solid,chart_count) VALUES('same.zip',0,1);"
        "UPDATE chart_meta SET add_date=123456;"
        "PRAGMA user_version=14"));
  }
  ChartRepository repository(path);
  assert(repository.EnsureReady());
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") == kExpectedChartSchemaVersion);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_meta") == 1);
  assert(queryInt(db.get(), "SELECT total_is_relative FROM chart_meta") == 0);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM archive_scan_cache") == 1);
  assert(queryInt(db.get(), "SELECT chart_count FROM archive_scan_cache") == 1);
  assert(queryInt(db.get(), "SELECT recognition_version FROM archive_scan_cache") == 0);
  assert(queryInt(db.get(), "SELECT add_date FROM chart_meta") == 123456);
  // The follow-up layout migration is additive as well: a library made by
  // the first bmson build must preserve both chart rows and archive caches.
  assert(execute(db.get(),
      "ALTER TABLE chart_meta DROP COLUMN bmson_mode_hint;"
      "PRAGMA user_version=15"));
  db.reset();
  ChartRepository reopened(path);
  assert(reopened.EnsureReady());
  db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_meta") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM archive_scan_cache") == 1);
  assert(queryInt(db.get(), "SELECT add_date FROM chart_meta") == 123456);
  assert(queryInt(db.get(), "SELECT length(bmson_mode_hint) FROM chart_meta") == 0);
}

void testDifficultyHashMigrationPreservesLibrary() {
  TempDirectory temporary;
  const auto path = temporary.path() / "difficulty-migration.db";
  auto meta = chartMeta(temporary.path());
  meta.MD5 = std::string(32, 'b');
  {
    ChartRepository repository(path);
    auto session = repository.OpenSession();
    assert(session && session->InsertChartMeta(meta));
    auto db = openDatabase(path);
    assert(db && execute(db.get(),
        "INSERT INTO difficulty_tables(id,name,symbol) VALUES(1,'Legacy','L');"
        "INSERT INTO difficulty_table_entries(table_id,level,sha256,md5) "
        "SELECT 1,'1',' A' || substr(sha256,2) || ' ','' FROM chart_meta "
        "UNION ALL SELECT 1,'2','',char(9) || 'B' || substr(md5,2) || char(13) FROM chart_meta;"
        "INSERT INTO difficulty_courses(id,table_id,name,course_key) "
        "VALUES(1,1,'Course','existing-key');"
        "INSERT INTO difficulty_course_entries(course_id,sha256,md5) "
        "SELECT 1,max(sha256),max(md5) FROM difficulty_table_entries;"
        "INSERT INTO archive_scan_cache(path,solid,chart_count) VALUES('keep.zip',0,1);"
        "PRAGMA user_version=16"));
  }

  ChartRepository reopened(path);
  auto session = reopened.OpenSession();
  assert(session && session->DifficultyTableLabelsForChart(meta) == "L1 / L2");
  auto db = openDatabase(path);
  assert(db && queryInt(db.get(), "PRAGMA user_version") == kExpectedChartSchemaVersion);
  assert(queryString(db.get(), "SELECT sha256 FROM difficulty_course_entries") == meta.SHA256);
  assert(queryString(db.get(), "SELECT md5 FROM difficulty_course_entries") == meta.MD5);
  assert(queryString(db.get(), "SELECT course_key FROM difficulty_courses") == "existing-key");
  assert(queryString(db.get(), "SELECT title FROM chart_meta") == meta.Title);
  assert(queryInt(db.get(), "SELECT chart_count FROM archive_scan_cache") == 1);
}

void testParserSemanticsMigrationIsResumable() {
  for (const int previousVersion : {12, 13}) {
  TempDirectory temporary;
  const auto path = temporary.path() / "parser-semantics.db";
  auto meta = chartMeta(temporary.path());
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->InsertChartMeta(meta));
  }
  {
    auto database = openDatabase(path);
    assert(execute(database.get(),
        "UPDATE chart_meta SET add_date=234567;"
        "CREATE TABLE chart_meta_rebuild_add_dates("
        "path TEXT PRIMARY KEY,add_date INTEGER NOT NULL) WITHOUT ROWID;"
        "INSERT INTO chart_meta_rebuild_add_dates SELECT path,123456 FROM chart_meta;"
        "INSERT INTO archive_scan_cache(path,solid,chart_count) VALUES('same.zip',0,1);"
        "INSERT INTO chart_scan_completed_archive(archive_path) VALUES('same.zip');"
        "PRAGMA user_version=" + std::to_string(previousVersion)));
  }
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 0);
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM archive_scan_cache") == 0);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM chart_scan_completed_archive") == 0);
    assert(queryInt(database.get(), "SELECT add_date FROM chart_meta_rebuild_add_dates") == 123456);
    assert(session->InsertChartMeta(meta));
    assert(queryInt(database.get(), "SELECT add_date FROM chart_meta") == 123456);
  }
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 1);
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "SELECT required FROM chart_meta_rebuild_state") == 1);
    assert(session->ClearChartMetadataRebuildRequired());
  }
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 1);
    auto database = openDatabase(path);
    assert(queryInt(database.get(), "SELECT required FROM chart_meta_rebuild_state") == 0);
    assert(queryInt(database.get(), "SELECT add_date FROM chart_meta") == 123456);
  }
  }
}

void testSolidArchiveClassificationMigration() {
  TempDirectory temporary;
  const auto path = temporary.path() / "solid-migration.db";
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    auto meta = chartMeta(temporary.path());
    assert(session && session->InsertChartMeta(meta));
  }
  {
    auto database = openDatabase(path);
    assert(execute(database.get(),
        "INSERT INTO archive_scan_cache(path, solid, chart_count) VALUES "
        "('old.7z',0,2),('upper.7Z',0,2),('comic.CB7',0,2),"
        "('known.7z',1,0),('keep.zip',0,1);"
        "INSERT INTO chart_scan_completed_archive(archive_path) VALUES "
        "('old.7z'),('keep.zip');"
        "PRAGMA user_version=10"));
  }
  {
    ChartRepository repository(path);
    assert(repository.EnsureReady());
    auto session = repository.OpenSession();
    assert(session && session->CountAllChartMeta() == 0);
    auto database = openDatabase(path);
    assert(queryInt(database.get(),
        "SELECT COUNT(*) FROM archive_scan_cache WHERE solid=0 "
        "AND lower(path) LIKE '%.7z'") == 0);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM archive_scan_cache") == 0);
    assert(queryInt(database.get(),
        "SELECT COUNT(*) FROM chart_scan_completed_archive WHERE archive_path='old.7z'") == 0);
    assert(queryInt(database.get(),
        "SELECT COUNT(*) FROM chart_scan_completed_archive WHERE archive_path='keep.zip'") == 0);
  }
}

void testUnicodeSolidArchiveNameSurvivesScanAndBrowsing() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  const auto path = temporary.path() / u8"\u97f3\u697d-\U0001f3b5.7z";
  std::ofstream(path) << "fixture";
  auto batch = session->BeginScanBatch();
  assert(batch);
  assert(batch->UpsertSolidArchive(
      {.path = path, .uncompressedSize = 4096, .fileCount = 2}));
  assert(batch->Commit());
  const std::u8string expectedName = u8"\u97f3\u697d-\U0001f3b5.7z";
  const std::string expectedUtf8(expectedName.begin(), expectedName.end());
  Database database = openDatabase(databasePath);
  assert(queryString(database.get(), "SELECT name FROM solid_archives") ==
         expectedUtf8);
  const MusicSelectBar directory{
      .id = {"container:solid-archives"},
      .kind = skin::MusicSelectBarKind::Container,
      .title = "Solid Archives (1)"};
  const auto records = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, directory, 0);
  assert(records.size() == 1);
  assert(records.front().solidArchive);
  assert(records.front().meta.Title == expectedUtf8);
  assert(records.front().meta.BmsPath == path);
}

void testSolidArchiveDirectoryLoadsOnlyArchiveRecords() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  auto ordinary = chartMeta(temporary.path());
  assert(session->InsertChartMeta(ordinary));
  auto batch = session->BeginScanBatch();
  assert(batch);
  for (const auto *name : {"alpha.7z", "beta.7z"}) {
    const auto path = temporary.path() / name;
    std::ofstream(path) << "fixture";
    assert(batch->UpsertSolidArchive({.path = path, .uncompressedSize = 4096,
                                       .fileCount = 2}));
  }
  assert(batch->Commit());
  const auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 0);
  assert(metadata.solidArchiveCount == 2);
  const MusicSelectBar directory{
      .id = {"container:solid-archives"},
      .kind = skin::MusicSelectBarKind::Container,
      .title = "Solid Archives (2)"};
  const auto records = MusicSelectRepositoryProjection::loadDirectoryRecords(
      *session, directory, 0);
  assert(records.size() == 2);
  assert(std::all_of(records.begin(), records.end(), [](const auto &record) {
    return record.solidArchive && record.archiveFileCount == 2 &&
           record.archiveUncompressedSize == 4096;
  }));
  const auto loaded = loadMusicSelectPhysicalDirectory(repository, metadata, directory,
      {}, {}, {}, {.modeFilter = "14KEY", .difficultyFilter = "ANOTHER"}, 0);
  assert(!loaded.provider && loaded.children.size() == 3);
  assert(loaded.children.front().id.value == "action:unzip-all-archives");
  assert(!loaded.children.front().chart && !loaded.children.front().sortable);
  for (const auto &child : std::span(loaded.children).subspan(1)) {
    assert(child.kind == skin::MusicSelectBarKind::Executable && child.chart &&
           child.chart->solidArchive && child.selectable);
  }
  MusicSelectBarManager manager(
      MusicSelectRepositoryProjection{}.projectRoot(metadata, {}, 1),
      {.modeFilter = "14KEY", .difficultyFilter = "ANOTHER"});
  assert(manager.select(directory.id));
  assert(manager.installChildren(directory.id, loaded.children));
  assert(manager.open(directory.id));
  const auto view = manager.readView();
  assert(view.rowCount() == 3 && view.resolvedModeFilter == "14KEY" &&
         view.resolvedDifficultyFilter == "ANOTHER");
  assert(view.rowAt(0).id.value == "action:unzip-all-archives");
  assert(musicSelectIsSolidArchiveAction(view.rowAt(1)));
  assert(!musicSelectIsSolidArchiveAction(directory));
  auto unavailable = view.rowAt(1);
  unavailable.chart->unavailable = true;
  assert(!musicSelectIsSolidArchiveAction(unavailable));
  const auto autoplay = loadMusicSelectPhysicalDirectoryAutoplay(repository, directory, 0);
  assert(autoplay.children.empty() && !autoplay.provider);
  std::stop_source cancelled;
  cancelled.request_stop();
  bool threw = false;
  try {
    (void)loadMusicSelectPhysicalDirectory(repository, metadata, directory,
        {}, {}, {}, {}, 0, cancelled.get_token());
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw);
}

void testChartMigrationReleaseFailureDoesNotReportSuccess() {
  TempDirectory temporary;
  const auto path = temporary.path() / "release-failure.db";
  {
    Database database = openDatabase(path);
    assert(database);
    assert(execute(database.get(),
                   "CREATE TABLE chart_meta(path TEXT PRIMARY KEY);"
                   "INSERT INTO chart_meta(path) VALUES ('legacy.bms');"
                   "PRAGMA user_version=2"));
  }

  ChartRepository repository(path);
  const std::uint64_t revisionBefore = repository.GetLibraryRevision();
  std::atomic<int> connections{0};
  {
    ScopedConnectionObserver observer(connections, nullptr, 1);
    assert(!repository.EnsureReady());
  }

  {
    Database database = openDatabase(path);
    assert(database);
    assert(queryInt(database.get(), "PRAGMA user_version") == 2);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM chart_meta") == 1);
    assert(queryInt(database.get(),
                    "SELECT COUNT(*) FROM sqlite_master WHERE type='table' "
                    "AND name='chart_meta_rebuild_state'") == 0);
  }
  assert(repository.GetLibraryRevision() == revisionBefore);

  assert(repository.EnsureReady());
  {
    Database database = openDatabase(path);
    assert(database);
    assert(queryInt(database.get(), "PRAGMA user_version") == kExpectedChartSchemaVersion);
    assert(queryInt(database.get(), "SELECT COUNT(*) FROM chart_meta") == 0);
    assert(queryInt(database.get(),
                    "SELECT required FROM chart_meta_rebuild_state "
                    "WHERE id=1") == 1);
  }
  assert(repository.GetLibraryRevision() == revisionBefore + 8);
}

void testLegacyIosContainerPathRebasesToCurrentDocuments() {
  const std::filesystem::path currentDocuments =
      "/private/var/mobile/Containers/Data/Application/"
      "b5702f7e-8d09-4559-b7c1-a9131a684b8a/Documents";
  const std::filesystem::path legacyPath =
      "/var/mobile/Containers/Data/Application/"
      "FEA6861E-8321-4800-8A2B-F79AC5C8E564/Documents/BMS";
  const auto rebased =
      chart_storage_identity::RebaseLegacyIOSDocumentsPath(legacyPath,
                                                            currentDocuments);
  assert(rebased == currentDocuments / "BMS");

  const std::filesystem::path externalPath =
      "/private/var/mobile/Containers/Shared/AppGroup/"
      "2887ECDB-CE93-49A5-97F6-A75107EDD35D/File Provider Storage/BMSFILES";
  assert(!chart_storage_identity::RebaseLegacyIOSDocumentsPath(
      externalPath, currentDocuments));

  // GetDocumentsPath() appends an empty subpath, leaving a trailing slash.
  const auto root = currentDocuments / "";
  const auto zip = "BMS/Pack.zip/Folder/song.bms";
  using chart_storage_identity::StoredIOSDocumentsPath;
  assert(StoredIOSDocumentsPath(currentDocuments, root) == "Documents");
  assert(StoredIOSDocumentsPath(root / zip, root) ==
         std::filesystem::path("Documents") / zip);
  assert(StoredIOSDocumentsPath(legacyPath / "song.bms", root) ==
         "Documents/BMS/song.bms");
  assert(!StoredIOSDocumentsPath(externalPath, root));
  assert(!StoredIOSDocumentsPath(root / "../Documents-copy/song.bms", root));
  assert(!StoredIOSDocumentsPath("Documents/BMS/song.bms", root));
  assert(!StoredIOSDocumentsPath(
      "/var/mobile/Containers/Data/Application/not-a-uuid/Documents/BMS", root));
}

void testIosUpdateRepairsPersistedChartPaths() {
  TempDirectory temporary;
  const auto path = temporary.path() / "ios-upgrade.db";
  assert(ChartRepository(path).EnsureReady());
  auto db = openDatabase(path);
  const std::string old =
      "/var/mobile/Containers/Data/Application/"
      "FEA6861E-8321-4800-8A2B-F79AC5C8E564/Documents/BMS";
  assert(db && execute(db.get(),
      "INSERT INTO chart_meta(path,folder,md5,sha256,add_date) VALUES"
      "('" + old + "/a.zip/song.bms','" + old + "/a.zip','m','s',123),"
      "('" + old + "/loose.bms','" + old + "','m2','s2',234),"
      "('Documents/BMS/loose.bms','" + old + "','m2','s2',567);"
      "INSERT INTO folder(path,adddate) VALUES('" + old + "',456),('Documents/BMS',890);"
      "INSERT INTO entries VALUES('" + old + "','bookmark',1),"
      "('Documents/BMS','',0),('/external/BMS','external',0);"
      "INSERT INTO archive_scan_cache(path,chart_count) VALUES('" + old + "/a.zip',1);"
      "INSERT INTO chart_favorites(chart_path) VALUES('" + old + "/a.zip/song.bms');"
      "INSERT INTO archive_unzip_recovery VALUES('" + old + "/a','" + old + "/a.zip','identity',0);"
      "INSERT INTO archive_unzip_recovery VALUES"
      "('Documents/BMS/b','Documents/BMS/old.zip','superseded',0),"
      "('" + old + "/b','" + old + "/b.zip','current',1);"
      "INSERT INTO chart_scan_checkpoint(id,last_path) VALUES(1,'" + old + "/a.zip');"
      "INSERT INTO chart_scan_completed_archive(archive_path) VALUES('" + old + "/a.zip');"
      "CREATE TABLE chart_meta_rebuild_add_dates(path TEXT PRIMARY KEY,add_date INTEGER) WITHOUT ROWID;"
      "INSERT INTO chart_meta_rebuild_add_dates VALUES('" + old + "/song.bms',789);"
      "CREATE TRIGGER interrupt BEFORE UPDATE ON archive_unzip_recovery "
      "BEGIN SELECT RAISE(ABORT,'interrupted'); END;"));

  using chart_repository_detail::MigrateIOSDocumentsPaths;
  assert(!MigrateIOSDocumentsPaths(db.get()));
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_meta WHERE path LIKE '/var/%'") == 2);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM archive_unzip_recovery") == 3);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_scan_checkpoint") == 1);
  assert(execute(db.get(), "DROP TRIGGER interrupt"));
  assert(MigrateIOSDocumentsPaths(db.get()));
  assert(MigrateIOSDocumentsPaths(db.get()));
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_meta") == 2);
  assert(queryInt(db.get(), "SELECT add_date FROM chart_meta WHERE "
                  "path='Documents/BMS/a.zip/song.bms' AND folder='Documents/BMS/a.zip'") == 123);
  assert(queryInt(db.get(), "SELECT add_date FROM chart_meta WHERE "
                  "path='Documents/BMS/loose.bms' AND folder='Documents/BMS'") == 234);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM folder") == 1);
  assert(queryInt(db.get(), "SELECT adddate FROM folder WHERE path='Documents/BMS'") == 456);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_scan_checkpoint") == 0);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_scan_completed_archive") == 0);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM entries") == 2);
  assert(queryInt(db.get(), "SELECT primary_storage_folder FROM entries "
                  "WHERE path='Documents/BMS' AND ios_bookmark='bookmark'") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM entries "
                  "WHERE path='/external/BMS' AND ios_bookmark='external'") == 1);
  assert(queryInt(db.get(), "SELECT chart_count FROM archive_scan_cache "
                  "WHERE path='Documents/BMS/a.zip'") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM chart_favorites "
                  "WHERE chart_path='Documents/BMS/a.zip/song.bms'") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM archive_unzip_recovery "
                  "WHERE output_folder='Documents/BMS/a' AND archive_path='Documents/BMS/a.zip' "
                  "AND archive_key='identity'") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM archive_unzip_recovery") == 2);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM archive_unzip_recovery "
                  "WHERE output_folder='Documents/BMS/b' AND archive_path='Documents/BMS/b.zip' "
                  "AND archive_key='current' AND delete_original=1") == 1);
  assert(queryInt(db.get(), "SELECT add_date FROM chart_meta_rebuild_add_dates "
                  "WHERE path='Documents/BMS/song.bms'") == 789);
}

const ChartEntry *entryAtPath(const std::vector<ChartEntry> &entries,
                              const std::filesystem::path &path) {
  const auto it = std::find_if(
      entries.begin(), entries.end(), [&path](const ChartEntry &entry) {
        return std::filesystem::path(entry.path).lexically_normal() ==
               path.lexically_normal();
      });
  return it == entries.end() ? nullptr : &*it;
}

void testRemovalIsAtomicScopedAndKeepsIndependentlyRegisteredSubtrees() {
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  TempDirectory temporary;
  const auto path = temporary.path() / "chart.db";
  ChartRepository repository(path);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  const auto parent = temporary.path() / "root";
  const auto child = parent / "child";
  const auto sibling = temporary.path() / "root-other";
  for (const auto &root : {parent, child, sibling}) {
    assert(session->InsertEntry(root));
  }
  for (const auto &root : {parent, child, child / "album", parent / "child!",
                           sibling}) {
    auto meta = chartMeta(root);
    assert(session->InsertChartMeta(meta));
  }
  Database database = openDatabase(path);
  for (const auto &sql : {
           "INSERT INTO folder(path,date,adddate) SELECT folder,45,67 FROM chart_meta",
           "INSERT INTO solid_archives(path) SELECT folder||'/solid.7z' FROM chart_meta",
           "INSERT INTO archive_scan_cache(path) SELECT path FROM solid_archives"}) {
    assert(execute(database.get(), sql));
  }
  const auto revision = repository.GetLibraryRevision();
  auto verify = [&](int charts, int entries) {
    for (const auto *table : {"chart_meta", "folder", "solid_archives",
                              "archive_scan_cache"}) {
      assert(queryInt(database.get(),
                      (std::string("SELECT count(*) FROM ") + table).c_str()) ==
             charts);
    }
    assert(queryInt(database.get(), "SELECT count(*) FROM folder WHERE adddate=67") ==
           charts);
    assert(session->SelectAllEntries().size() == entries);
  };
  deniedDeleteTable = "folder";
  assert(!session->ClearChartMeta());
  deniedDeleteTable.clear();
  verify(5, 3);
  int count = 0;
  deniedChartReadColumn = "path";
  assert(!session->DeleteEntryAndChartMetaInDirectory(parent, count));
  deniedChartReadColumn.clear();
  verify(5, 3);
  for (const auto *table : {"archive_scan_cache", "folder", "entries",
                            "chart_scan_checkpoint"}) {
    deniedDeleteTable = table;
    assert(!session->DeleteEntryAndChartMetaInDirectory(parent, count));
    deniedDeleteTable.clear();
    assert(count == -1);
    verify(5, 3);
    assert(repository.GetLibraryRevision() == revision);
  }
  deniedChartReadColumn = "artist";
  observeRevisionAtCommit = &repository;
  assert(session->DeleteEntryAndChartMetaInDirectory(parent, count));
  observeRevisionAtCommit = nullptr;
  deniedChartReadColumn.clear();
  assert(revisionAtCommit == revision);
  assert(repository.GetLibraryRevision() == revision + 1);
  assert(count == 2);
  verify(3, 2);
  assert(execute(database.get(),
                 "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 "
                 "FROM n WHERE i<513) INSERT INTO folder(path,date,adddate) "
                 "SELECT folder||'/sub-'||i,45,67 FROM chart_meta,n "
                 "WHERE folder LIKE '%/child'"));
  assert(queryInt(database.get(), "SELECT count(*) FROM folder") == 516);
  assert(session->DeleteEntryAndChartMetaInDirectory(child, count));
  assert(count == 2);
  verify(1, 1);
  assert(session->ClearChartMeta());
  verify(0, 1);
}

void testFindBmsDownloadEntrySelectionLifecycle() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);

  const auto fallback = ChartRepository::DefaultBmsFolderPath();
  const auto first = temporary.path() / "first";
  const auto second = temporary.path() / "second";
  assert(session->InsertEntry(fallback));
  assert(!session->SelectPrimaryStorageEntry());

  assert(session->InsertEntry(first, "first-bookmark"));
  auto selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == first);
  assert(selected->primaryStorageFolder);
  assert(selected->primaryStorageEligible);

  assert(session->InsertEntry(first, "updated-bookmark"));
  assert(session->InsertEntry(second, "second-bookmark"));
  selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == first);
  assert(selected->iosBookmark == "updated-bookmark");

  assert(session->SetPrimaryStorageEntry(second));
  selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == second);

  int removedChartCount = -1;
  assert(session->DeleteEntryAndChartMetaInDirectory(second,
                                                     removedChartCount));
  selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == first);

  assert(session->DeleteEntryAndChartMetaInDirectory(first,
                                                     removedChartCount));
  assert(!session->SelectPrimaryStorageEntry());
  const auto entries = session->SelectEffectiveEntries();
  const auto *fallbackEntry = entryAtPath(entries, fallback);
#if !TARGET_OS_ANDROID
  assert(fallbackEntry != nullptr);
  assert(fallbackEntry->removable);
#endif
  if (fallbackEntry != nullptr) {
    assert(!fallbackEntry->primaryStorageFolder);
    assert(!fallbackEntry->primaryStorageEligible);
  }
}

void testFindBmsDownloadEntryRejectsIneligiblePaths() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);

  const std::filesystem::path virtualTree =
      std::filesystem::path("@androidtree@") / "tree-id" / "Charts";
  const auto normal = temporary.path() / "normal";
  assert(session->InsertEntry(virtualTree, "content://tree/example"));
  assert(!session->SelectPrimaryStorageEntry());
  assert(!session->SetPrimaryStorageEntry(virtualTree));
  assert(!session->SetPrimaryStorageEntry(temporary.path() / "missing"));
  const std::filesystem::path virtualArchive = "@androidarchive@/archive-id/chart.zip";
  assert(session->InsertEntry(virtualArchive, "android-archive-uri:content://archive/example"));
  assert(!session->SelectPrimaryStorageEntry());
  assert(!session->SetPrimaryStorageEntry(virtualArchive));


  assert(session->InsertEntry(normal));
  const auto entries = session->SelectAllEntries();
  const auto *virtualEntry = entryAtPath(entries, virtualTree);
  assert(virtualEntry != nullptr);
  assert(!virtualEntry->primaryStorageEligible);
  assert(!virtualEntry->primaryStorageFolder);
  assert(session->SelectPrimaryStorageEntry());
}

void testFindBmsDownloadEntryMigratesLegacyAndNormalizesDuplicates() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  const auto first = temporary.path() / "legacy-first";
  const auto second = temporary.path() / "legacy-second";
  {
    Database database = openDatabase(databasePath);
    assert(database);
    assert(execute(database.get(),
                   "CREATE TABLE entries (path TEXT PRIMARY KEY, "
                   "ios_bookmark TEXT DEFAULT '')"));
    assert(execute(database.get(),
                   "INSERT INTO entries(path) VALUES ('" +
                       first.generic_string() + "')"));
    assert(execute(database.get(),
                   "INSERT INTO entries(path) VALUES ('" +
                       second.generic_string() + "')"));
  }

  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  auto selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == first);

  {
    Database database = openDatabase(databasePath);
    assert(database);
    assert(execute(database.get(),
                   "UPDATE entries SET primary_storage_folder = 1"));
  }
  selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == first);

  Database verification = openDatabase(databasePath);
  assert(verification);
  assert(queryInt(verification.get(),
                  "SELECT COUNT(*) FROM entries "
                  "WHERE primary_storage_folder = 1") == 1);
}

void testEntryMutationsPreserveOriginalDatabasePathKey() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  const auto first = temporary.path() / "first";
  const auto second = temporary.path() / "second";
  const auto storedSecond = temporary.path() / "alias" / ".." / "second";
  {
    Database database = openDatabase(databasePath);
    assert(database);
    assert(execute(database.get(),
                   "CREATE TABLE entries (path TEXT PRIMARY KEY, "
                   "ios_bookmark TEXT DEFAULT '', "
                   "primary_storage_folder INTEGER NOT NULL DEFAULT 0)"));
    assert(execute(database.get(),
                   "INSERT INTO entries(path) VALUES ('" +
                       first.generic_string() + "')"));
    assert(execute(database.get(),
                   "INSERT INTO entries(path) VALUES ('" +
                       storedSecond.generic_string() + "')"));
  }

  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  auto selected = session->SelectPrimaryStorageEntry();
  assert(selected && std::filesystem::path(selected->path) == first);

  assert(session->SetPrimaryStorageEntry(second));
  selected = session->SelectPrimaryStorageEntry();
  assert(selected &&
         std::filesystem::path(selected->path).lexically_normal() == second);

  assert(session->DeleteEntry(second));
  const auto entries = session->SelectAllEntries();
  assert(entryAtPath(entries, second) == nullptr);
}

void testEntryUpsertPreservesOriginalDatabasePathKey() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  const auto resolvedPath = temporary.path() / "charts";
  const auto storedPath = temporary.path() / "alias" / ".." / "charts";
  {
    Database database = openDatabase(databasePath);
    assert(database);
    assert(execute(database.get(),
                   "CREATE TABLE entries (path TEXT PRIMARY KEY, "
                   "ios_bookmark TEXT DEFAULT '', "
                   "primary_storage_folder INTEGER NOT NULL DEFAULT 0)"));
    assert(execute(database.get(),
                   "INSERT INTO entries(path, ios_bookmark) VALUES ('" +
                       storedPath.generic_string() + "', 'old-bookmark')"));
  }

  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  assert(session->InsertEntry(resolvedPath, "updated-bookmark"));

  const auto entries = session->SelectAllEntries();
  assert(entries.size() == 1);
  assert(entryAtPath(entries, resolvedPath) != nullptr);
  assert(entries.front().iosBookmark == "updated-bookmark");

  Database verification = openDatabase(databasePath);
  assert(verification);
  assert(queryInt(verification.get(), "SELECT COUNT(*) FROM entries") == 1);
  assert(queryString(verification.get(), "SELECT path FROM entries") ==
         storedPath.generic_string());
}

} // namespace

void testMetadataFolderMergePreservesNormalizedDuplicatesAndScales() {
  TempDirectory temporary;
  const auto databasePath = temporary.path() / "chart.db";
  ChartRepository repository(databasePath);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  Database database = openDatabase(databasePath);
  assert(database);
  assert(execute(database.get(),
      "INSERT INTO folder(path,date,adddate) VALUES "
      "('/songs/alias/../kept',123,456),('/songs/kept',789,987)"));
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,md5,sha256) VALUES "
      "('/songs/kept/chart.bms','/songs/kept','',''),"
      "('/songs/new/a.bms','/songs/alias/../new','',''),"
      "('/songs/new/b.bms','/songs/new','','')"));
  const auto originalFolders = session->SelectFolderRecords();
  const auto merged = MusicSelectRepositoryProjection::loadMetadata(*session, 0);
  assert(merged.folders.size() == 3);
  for (std::size_t index = 0; index < originalFolders.size(); ++index) {
    assert(merged.folders[index].path == originalFolders[index].path);
    assert(merged.folders[index].dateSeconds == originalFolders[index].dateSeconds);
    assert(merged.folders[index].addDateSeconds == originalFolders[index].addDateSeconds);
  }
  assert(std::filesystem::path(merged.folders.back().path).lexically_normal() ==
         std::filesystem::path("/songs/new"));
  assert(merged.folders.back().dateSeconds == 0);
  assert(merged.folders.back().addDateSeconds == 0);
  assert(execute(database.get(),
      "WITH RECURSIVE sequence(number) AS (SELECT 1 UNION ALL "
      "SELECT number+1 FROM sequence WHERE number < 12000) "
      "INSERT INTO chart_meta(path,folder,md5,sha256) SELECT "
      "'/library/folder-'||number||'/chart.bms',"
      "'/library/folder-'||number,'','' FROM sequence"));
  const auto started = std::chrono::steady_clock::now();
  const auto large = MusicSelectRepositoryProjection::loadMetadata(*session, 0);
  const auto elapsed = std::chrono::steady_clock::now() - started;
  std::fprintf(stderr, "12000-folder metadata merge: %.3f seconds\n",
               std::chrono::duration<double>(elapsed).count());
  assert(large.folders.size() == 12003);
  assert(elapsed < std::chrono::seconds(5));
}

namespace {

MusicSelectBar physicalDirectory(const std::filesystem::path &path) {
  return {.id = {"folder:" + path.generic_string()},
          .kind = skin::MusicSelectBarKind::Folder,
          .directoryPath = path,
          .childrenLoaded = false};
}

void clearPhysicalDirectoryTrace() {
  std::lock_guard lock(traceMutex);
  tracedStatements.clear();
  physicalDirectoryPages.clear();
}

std::vector<std::size_t> physicalDirectoryPageSizes() {
  std::vector<std::size_t> sizes;
  std::lock_guard lock(traceMutex);
  for (const auto &page : physicalDirectoryPages) {
    sizes.push_back(page.limit);
  }
  return sizes;
}

void testPhysicalDirectoryCategoriesAndEmptyFoldersUseOnlyMetadata() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  auto database = openDatabase(repository.DatabasePath());
  assert(database);
  const auto root = temporary.path() / "library";
  assert(execute(database.get(),
      "INSERT INTO folder(path,date,adddate) VALUES ('" +
      (root / "category").generic_string() + "',123,456),('" +
      (root / "empty").generic_string() + "',789,987)"));
  auto nested = chartMeta(root / "category" / "song");
  assert(session->InsertChartMeta(nested));
  const auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 0);
  clearPhysicalDirectoryTrace();
  deniedChartReadColumn = "title";
  const auto loaded = loadMusicSelectPhysicalDirectory(
      repository, metadata, physicalDirectory(root), {}, {}, temporary.path(), {}, 0);
  assert(!loaded.provider);
  assert(loaded.children.size() == 2);
  assert(loaded.children[0].directoryPath == root / "category");
  assert(loaded.children[0].title == "category");
  assert(loaded.children[0].presentation.addDateSeconds == 456);
  assert(loaded.children[1].directoryPath == root / "empty");
  assert(loaded.children[1].presentation.addDateSeconds == 987);
  for (const auto &child : loaded.children) {
    assert(child.kind == skin::MusicSelectBarKind::Folder);
    assert(!child.childrenLoaded);
    assert(!child.chart);
  }
  const auto empty = loadMusicSelectPhysicalDirectory(
      repository, metadata, physicalDirectory(root / "empty"), {}, {},
      temporary.path(), {}, 0);
  assert(empty.children.empty() && !empty.provider);
  const auto absent = loadMusicSelectPhysicalDirectory(
      repository, metadata, physicalDirectory(root / "absent"), {}, {},
      temporary.path(), {}, 0);
  assert(absent.children.empty() && !absent.provider);
  deniedChartReadColumn.clear();
  assert(!traced("@recursive_folder"));
  assert(physicalDirectoryPageSizes().empty());
}

void testPhysicalDirectoryOwnAndMixedSongsMatchRawSubtree() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  const auto root = temporary.path() / "songs";
  const auto directory = physicalDirectory(root);
  auto own = chartMeta(root);
  own.Title = "Own";
  assert(session->InsertChartMeta(own));
  auto loaded = loadMusicSelectPhysicalDirectory(
      repository, {}, directory, {}, {}, temporary.path(), {}, 0);
  assert(loaded.children.empty() && loaded.provider);
  assert(loaded.provider->size() == 1);
  assert(loaded.provider->at(0).chart->meta.BmsPath == own.BmsPath);
  auto nested = chartMeta(root / "nested" / "leaf");
  nested.Title = "Nested";
  nested.SHA256.assign(64, 'b');
  assert(session->InsertChartMeta(nested));
  auto immediate = chartMeta(root / "immediate");
  immediate.Title = "Immediate";
  immediate.SHA256.assign(64, 'c');
  assert(session->InsertChartMeta(immediate));
  auto outside = chartMeta(temporary.path() / "songs-other");
  outside.Title = "Outside";
  outside.SHA256.assign(64, 'd');
  assert(session->InsertChartMeta(outside));
  auto duplicate = own;
  duplicate.BmsPath = root / "duplicate.bms";
  assert(session->InsertChartMeta(duplicate));
  clearPhysicalDirectoryTrace();
  loaded = loadMusicSelectPhysicalDirectory(
      repository, {}, directory, {}, {}, temporary.path(), {}, 0);
  assert(loaded.children.empty() && loaded.provider);
  assert(loaded.provider->size() == 3);
  assert(loaded.provider->at(0).chart->meta.BmsPath == immediate.BmsPath);
  assert(loaded.provider->at(1).chart->meta.BmsPath == nested.BmsPath);
  assert(loaded.provider->at(2).chart->meta.BmsPath == own.BmsPath);
  assert(physicalDirectoryPageSizes() == std::vector<std::size_t>{3});
  const auto page = tracedStatementContaining("LIMIT @selector_limit OFFSET @selector_offset");
  assert(!page.empty());
  assert(page.find("stage_file") != std::string::npos);
  assert(page.find("representative.path") != std::string::npos);
  assert(page.find("preferred") == std::string::npos);
  assert(!traced("WHERE cm.path IN ("));
}

std::string physicalChartHash(int number) {
  const auto digits = std::to_string(number);
  return std::string(64 - digits.size(), '0') + digits;
}

void seedPhysicalDirectoryPages(ChartRepository &repository,
                                const std::filesystem::path &root,
                                int count = 320) {
  auto database = openDatabase(repository.DatabasePath());
  assert(database);
  const auto path = root.generic_string();
  assert(execute(database.get(),
      "WITH RECURSIVE rows(number) AS (SELECT 1 UNION ALL "
      "SELECT number+1 FROM rows WHERE number < " + std::to_string(count) + ") "
      "INSERT INTO chart_meta(path,folder,md5,sha256,title) SELECT '" + path +
      "' || CASE WHEN number<=160 THEN '' WHEN number<=240 THEN '/nested' "
      "ELSE '/nested/leaf' END || printf('/song-%03d.bms',number), '" + path +
      "' || CASE WHEN number<=160 THEN '' WHEN number<=240 THEN '/nested' "
      "ELSE '/nested/leaf' END, printf('%032d',number), printf('%064d',number), "
      "printf('Song %03d',number) FROM rows"));
  assert(execute(database.get(),
      "UPDATE chart_meta SET subtitle='Subtitle', genre='Genre', artist='Artist', "
      "sub_artist='Sub artist', difficulty=4, level=12.5, keys=14, player=2, "
      "total_notes=901, total_scratch_notes=23, total_backspin_notes=17, "
      "total_long_notes=41, ln_mode=0, min_bpm=87.25, max_bpm=231.5, "
      "length=5123456789, has_bpm_stop=1, has_scroll_change=1, "
      "stage_file='stage.png', banner='banner.png', back_bmp='back.png', "
      "preview='preview.ogg', bpm=150, total=200, has_total=1, rank=1, "
      "has_document=1, has_bga=1, has_random_sequence=1, "
      "total_landmine_notes=11, most_prevalent_bpm=155, add_date=1234"));
}

void testPhysicalDirectoryPagesOwnWorkerSessionAndRichProjectionInputs() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root);
  auto session = repository.OpenSession();
  assert(session);
  const auto scoredPath = root / "song-160.bms";
  const auto hydrated = session->SelectChartMetaByPaths(
      std::array<std::filesystem::path, 1>{scoredPath});
  assert(hydrated.status == ChartMetaPathBatchReadStatus::Loaded);
  const auto record = hydrated.records.front();
  assert(session->SetFavorite(record.meta, true));
  assert(session->SetSongReviewFavorite(record.meta.SHA256, 3));
  ScoreRepository scores(temporary.path() / "score.db");
  scores.SetChartDatabasePath(repository.DatabasePath());
  assert(scores.EnsureSchema());
  seedChartScore(scores.GetDatabasePath(), scoredPath.generic_string(), record.meta.MD5,
                 record.meta.SHA256, 1, kClearTypeNormalClearRank, 950);
  seedChartScore(scores.GetDatabasePath(), scoredPath.generic_string(), record.meta.MD5,
                 record.meta.SHA256, 2, kClearTypeFailedRank, 800);
  seedChartScore(scores.GetDatabasePath(), scoredPath.generic_string(), record.meta.MD5,
                 record.meta.SHA256, 2, kClearTypeExHardClearRank, 200);
  seedChartScore(scores.GetDatabasePath(), "other.bms", std::string(29, '0') + "310",
                 physicalChartHash(310), 2, kClearTypeNormalClearRank, 600);
  auto best = std::make_shared<const ScoreBestCache>(scores.LoadBestScores());
  auto clears =
      std::make_shared<const ScoreClearRankCache>(scores.LoadBestClearRanks());
  const auto expectedScore = best->bestFor(record.meta, 2);
  assert(expectedScore && expectedScore->score == 800);
  assert(clears->bestRankFor(record.meta, 2) == kClearTypeExHardClearRank);
  const auto profile = temporary.path() / "profile";
  std::filesystem::create_directories(profile / "replay");
  std::ofstream(profile / "replay" / ("C" + physicalChartHash(160) + ".brd"));
  std::ofstream(profile / "replay" / ("C" + physicalChartHash(160) + "_3.brd"));
  auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 2);
  auto directory = physicalDirectory(root);
  const auto context = directory.id.value;
  auto replayRoot = profile;
  MusicSelectBarManagerConfig config{"14KEY", "ALL", "TITLE"};
  std::stop_source cancellation;
  clearPhysicalDirectoryTrace();
  auto worker = std::async(std::launch::async, [&] {
    const auto workerMetadata = metadata;
    const auto workerDirectory = directory;
    const auto workerReplayRoot = replayRoot;
    const auto workerConfig = config;
    return loadMusicSelectPhysicalDirectory(
        repository, workerMetadata, workerDirectory, best, clears,
        workerReplayRoot, workerConfig, 2, cancellation.get_token());
  });
  auto loaded = worker.get();
  assert(loaded.children.empty() && loaded.provider);
  assert(loaded.provider->size() == 320);
  assert(physicalDirectoryPageSizes() == (std::vector<std::size_t>{128, 64}));
  const auto page = tracedStatementContaining("LIMIT @selector_limit OFFSET @selector_offset");
  assert(!page.empty() && page.find("stage_file") != std::string::npos);
  assert(!traced("WHERE cm.path IN ("));
  clearPhysicalDirectoryTrace();
  assert(loaded.provider->at(0).id.value == context + ":sha256:" + physicalChartHash(1));
  assert(loaded.provider->at(319).id.value == context + ":sha256:" + physicalChartHash(320));
  assert(physicalDirectoryPageSizes().empty());
  cancellation.request_stop();
  best.reset();
  clears.reset();
  metadata = {};
  directory = {};
  replayRoot.clear();
  config = {};
  session.reset();
  const auto bar = loaded.provider->at(159);
  assert(physicalDirectoryPageSizes() == std::vector<std::size_t>{128});
  assert(bar.id.value == context + ":sha256:" + physicalChartHash(160));
  assert(bar.title == "Song 160 Subtitle");
  assert(bar.selectable && bar.presentation.exists);
  assert(bar.chart && bar.chart->meta.BmsPath == scoredPath);
  const auto &rich = *bar.chart;
  assert(rich.meta.Folder == root);
  assert(rich.meta.Title == "Song 160" && rich.meta.SubTitle == "Subtitle");
  assert(rich.meta.Artist == "Artist" && rich.meta.SubArtist == "Sub artist");
  assert(rich.meta.Genre == "Genre");
  assert(rich.meta.StageFile == "stage.png" && rich.meta.Banner == "banner.png");
  assert(rich.meta.BackBmp == "back.png" && rich.meta.Preview == "preview.ogg");
  assert(rich.meta.MD5 == std::string(29, '0') + "160");
  assert(rich.meta.SHA256 == physicalChartHash(160));
  assert(rich.meta.Bpm == 150 && rich.meta.MostPrevalentBpm == 155);
  assert(rich.meta.MinBpm == 87.25 && rich.meta.MaxBpm == 231.5);
  assert(rich.meta.Total == 200 && rich.meta.HasTotal);
  assert(rich.meta.Rank == 1 && rich.meta.Player == 2);
  assert(rich.meta.KeyMode == 14 && rich.meta.PlayLevel == 12.5);
  assert(rich.meta.Difficulty == 4 && rich.meta.LnMode == 0);
  assert(rich.meta.PlayLength == 5123456789);
  assert(rich.meta.TotalNotes == 901 && rich.meta.TotalScratchNotes == 23);
  assert(rich.meta.TotalBackSpinNotes == 17 && rich.meta.TotalLongNotes == 41);
  assert(rich.meta.TotalLandmineNotes == 11);
  assert(rich.hasDocument && rich.hasBga && rich.hasRandomSequence);
  assert(rich.hasBpmStop && rich.hasScrollChange);
  assert(rich.favorite && rich.songReviewFavorite == 3);
  assert(rich.addDateSeconds == 1234);
  assert(!rich.unavailable && !rich.solidArchive);
  assert(rich.downloadUrl.empty() && rich.appendDownloadUrl.empty());
  assert(!rich.originalMd5s);
  assert(bar.presentation.addDateSeconds == 1234);
  assert(bar.presentation.level == 12 && bar.presentation.difficulty == 4);
  assert(bar.presentation.lamp == 7);
  assert(bar.presentation.featureFlags == (skin::MusicSelectFeatureUndefinedLn |
      skin::MusicSelectFeatureMine | skin::MusicSelectFeatureRandom));
  assert(bar.replayExists == (std::array<bool, 4>{true, false, false, true}));
  assert(bar.score && bar.score->score == 800 && bar.score->maxScore == 1000);
  assert(bar.score->clearType == kClearTypeFailedRank);
  assert(bar.score->judgementCounts == expectedScore->judgementCounts);
  assert(bar.score->fast == expectedScore->fast && bar.score->slow == expectedScore->slow);
  assert(bar.score->playCount == expectedScore->playCount);
  assert(bar.score->clearCount == expectedScore->clearCount);
  assert(bar.score->lastPlayedUnixSeconds == expectedScore->lastPlayedUnixSeconds);
  assert(bar.score->maxCombo == expectedScore->maxCombo);
  assert(bar.score->comboBreak == expectedScore->comboBreak);
  assert(bar.score->badPoints == expectedScore->badPoints);
  assert(bar.score->averageJudgeMicros == expectedScore->averageJudgeMicros);
  assert(bar.score->finalGauge == expectedScore->finalGauge);
  assert(bar.score->createdAt == expectedScore->createdAt);
  assert(bar.score->attemptId == expectedScore->attemptId);
  assert(bar.score->bestOrderTime == expectedScore->bestOrderTime);
  assert(bar.score->source == expectedScore->source);
  for (std::size_t position = 0; position < 320; ++position) {
    const MusicSelectBarId id{context + ":sha256:" + physicalChartHash(position + 1)};
    assert(loaded.provider->at(position).id == id);
    assert(loaded.provider->indexOf(id) == position);
  }
  loaded.provider->configure("14KEY", "ALL", "SCORE");
  assert(loaded.provider->at(0).chart->meta.SHA256 == physicalChartHash(310));
  assert(loaded.provider->at(1).id == bar.id);
  loaded.provider->configure("14KEY", "ALL", "CLEAR");
  assert(loaded.provider->at(0).chart->meta.SHA256 == physicalChartHash(310));
  assert(loaded.provider->at(1).id == bar.id);
  assert(loaded.provider->at(1).presentation.lamp == 7);
}

void testPhysicalDirectoryScoreFilteredRandomSelection() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root, 20);
  auto best = std::make_shared<ScoreBestCache>();
  auto clears = std::make_shared<ScoreClearRankCache>();
  best->scoreBySha256[physicalChartHash(1)].snapshots[2] = ScoreBestSnapshot{.playCount = 2};
  best->scoreBySha256[physicalChartHash(2)].snapshots[2] = ScoreBestSnapshot{.playCount = 3};
  clears->rankBySha256[physicalChartHash(1)].ranks[2] = kClearTypeFailedRank;
  clears->rankBySha256[physicalChartHash(2)].ranks[2] = kClearTypeNormalClearRank;
  const auto directory = physicalDirectory(root);
  auto loaded = loadMusicSelectPhysicalDirectory(
      repository, {}, directory, best, clears, temporary.path(), {}, 2);
  assert(loaded.provider && loaded.provider->randomCandidateCount() == 20);
  assert(loaded.provider->randomCandidateCount(ChartSelectorRandomFilter::NoPlay) == 18);
  assert(loaded.provider->randomCandidateCount(ChartSelectorRandomFilter::Failed) == 1);
  const auto failed = loaded.provider->randomCandidateAt(0, ChartSelectorRandomFilter::Failed);
  assert(failed.chart->meta.SHA256 == physicalChartHash(1));
  assert(failed.score->playCount == 2 && failed.presentation.lamp == 1);
  const auto unplayed = loaded.provider->randomCandidateAt(17, ChartSelectorRandomFilter::NoPlay);
  assert(unplayed.chart->meta.SHA256 == physicalChartHash(20) && !unplayed.score);
  auto clone = loaded.provider->clone();
  clone->configure("ALL", "ALL", "LEVEL");
  assert(clone->randomCandidateCount(ChartSelectorRandomFilter::Failed) == 1);
  assert(clone->randomCandidateAt(0, ChartSelectorRandomFilter::Failed).id == failed.id);
  assert(loaded.provider->diagnostic().empty());
}

void testPhysicalDirectoryFirstPageDoesNotVisitWholeFolder() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root);
  clearPhysicalDirectoryTrace();
  const auto loaded = loadMusicSelectPhysicalDirectory(
      repository, {}, physicalDirectory(root), {}, {}, temporary.path(), {}, 0);
  assert(loaded.provider && loaded.provider->size() == 320);
  assert(loaded.provider->at(0).chart.has_value());
  assert(!traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
  assert(!traced("WHERE cm.path IN ("));
  assert(physicalDirectoryPageSizes() == (std::vector<std::size_t>{128, 64}));
  {
    std::lock_guard lock(traceMutex);
    assert(physicalDirectoryPages[0].offset == 0);
    assert(physicalDirectoryPages[0].rows == 128);
    assert(physicalDirectoryPages[1].offset == 0);
    assert(physicalDirectoryPages[1].rows == 64);
  }
  clearPhysicalDirectoryTrace();
  assert(loaded.provider->at(127).chart.has_value());
  assert(loaded.provider->at(256).chart->meta.SHA256 == physicalChartHash(257));
  assert(loaded.provider->at(319).chart->meta.SHA256 == physicalChartHash(320));
  assert(physicalDirectoryPageSizes().empty());
}

void testPhysicalDirectoryCancellationAcrossProbeCountAndPriming() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root);
  const auto directory = physicalDirectory(root);
  const std::array phases{
      std::pair{"", 0}, std::pair{"SELECT 1 FROM chart_meta cm", 0},
      std::pair{"SELECT COUNT(*) FROM (SELECT cm.sha256 FROM chart_meta cm", 1},
      std::pair{"LIMIT @selector_limit OFFSET @selector_offset", 0}};
  for (const auto &[sql, rows] : phases) {
    clearPhysicalDirectoryTrace();
    std::stop_source cancellation;
    readCancellation = &cancellation;
    cancelReadSql = sql;
    cancelReadAfterRows = rows;
    observedReadRows = 0;
    if (cancelReadSql.empty()) cancellation.request_stop();
    const auto connectionsBefore = connections.load();
    bool threw = false;
    try {
      (void)loadMusicSelectPhysicalDirectory(repository, {}, directory, {}, {},
          temporary.path(), {}, 0, cancellation.get_token());
    } catch (const std::runtime_error &) {
      threw = true;
    }
    readCancellation = nullptr;
    cancelReadSql.clear();
    assert(threw && cancellation.stop_requested());
    if (std::string_view(sql).empty()) assert(connections == connectionsBefore);
    if (std::string_view(sql) == "LIMIT @selector_limit OFFSET @selector_offset") {
      assert(physicalDirectoryPageSizes() == std::vector<std::size_t>{128});
    } else {
      assert(physicalDirectoryPageSizes().empty());
    }
  }
  const auto retried = loadMusicSelectPhysicalDirectory(
      repository, {}, directory, {}, {}, temporary.path(), {}, 0);
  assert(retried.provider && retried.provider->size() == 320);
}

void testPhysicalDirectoryDurationOverflowMatchesLegacyIndex() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  const auto root = temporary.path() / "songs";
  const auto directory = physicalDirectory(root);
  for (int number = 1; number <= 3; ++number) {
    auto meta = chartMeta(root);
    meta.BmsPath = root / (std::to_string(number) + ".bms");
    meta.Title = "Song " + std::to_string(number);
    meta.SHA256 = physicalChartHash(number);
    meta.TotalLongNotes = 0;
    meta.TotalBackSpinNotes = 0;
    meta.LnMode = 0;
    assert(session->InsertChartMeta(meta));
  }
  const auto clears = std::make_shared<const ScoreClearRankCache>();
  {
    ScoreBestCache scores;
    const std::array<std::int64_t, 3> durations{
        0, 1, static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1};
    for (std::size_t position = 0; position < durations.size(); ++position) {
      scores.scoreBySha256[physicalChartHash(static_cast<int>(position) + 1)]
          .snapshots[0] = ScoreBestSnapshot{.averageJudgeMicros = durations[position]};
    }
    const auto best = std::make_shared<const ScoreBestCache>(std::move(scores));
    MusicSelectSongIndex reference(directory.id.value);
    session->VisitChartMetaSelection(root, [&](const ChartMetaRecord &record) {
      reference.add(record, best->bestFor(record.meta, 0),
                    clears->bestRankFor(record.meta, 0));
    });
    reference.finish();
    const auto resolved = reference.configure("ALL", "ALL", "DURATION");
    assert(reference.size() == 3);
    const auto verify = [&](const std::shared_ptr<MusicSelectRowProvider> &provider) {
      assert(provider && provider->size() == reference.size());
      for (std::size_t position = 0; position < reference.size(); ++position) {
        const auto &bar = provider->at(position);
        assert(bar.id == reference.idAt(position));
        assert(bar.chart && bar.chart->meta.BmsPath == reference.pathAt(position));
        assert(bar.score && bar.score->averageJudgeMicros ==
            best->bestFor(bar.chart->meta, 0)->averageJudgeMicros);
        assert(provider->indexOf(bar.id) == position);
      }
    };
    clearPhysicalDirectoryTrace();
    const auto initial = loadMusicSelectPhysicalDirectory(repository, {}, directory,
        best, clears, temporary.path(), {"ALL", "ALL", "DURATION"}, 0);
    assert(initial.children.empty());
    verify(initial.provider);
    assert(traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
    assert(traced("WHERE cm.path IN ("));

    clearPhysicalDirectoryTrace();
    const auto configured = loadMusicSelectPhysicalDirectory(repository, {}, directory,
        best, clears, temporary.path(), {"ALL", "ALL", "TITLE"}, 0);
    assert(configured.provider && configured.provider->size() == 3);
    assert(!traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
    clearPhysicalDirectoryTrace();
    assert(configured.provider->configure("ALL", "ALL", "DURATION") == resolved);
    verify(configured.provider);
    assert(traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
    assert(traced("WHERE cm.path IN ("));

    clearPhysicalDirectoryTrace();
    configured.provider->configure("ALL", "ALL", "TITLE");
    assert(configured.provider->at(0).chart->meta.SHA256 == physicalChartHash(1));
    assert(!traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
    assert(traced("LIMIT @selector_limit OFFSET @selector_offset"));
  }
}

void testPhysicalDirectoryDurationFallbackRejectsReplacedIdentity() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  const auto directory = physicalDirectory(root);
  seedPhysicalDirectoryPages(repository, root);
  auto session = repository.OpenSession();
  assert(session);
  ScoreBestCache scores;
  for (int number = 1; number <= 320; ++number) {
    const auto duration = number == 320
        ? static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 2
        : 0;
    scores.scoreBySha256[physicalChartHash(number)].snapshots[2] =
        ScoreBestSnapshot{.averageJudgeMicros = duration};
  }
  const auto best = std::make_shared<const ScoreBestCache>(std::move(scores));
  const auto clears = std::make_shared<const ScoreClearRankCache>();
  MusicSelectSongIndex reference(directory.id.value);
  session->VisitChartMetaSelection(root, [&](const ChartMetaRecord &record) {
    reference.add(record, best->bestFor(record.meta, 2),
                  clears->bestRankFor(record.meta, 2));
  });
  reference.finish();
  reference.configure("ALL", "ALL", "DURATION");
  assert(reference.size() == 320);
  constexpr std::size_t position = 128;
  const auto originalId = reference.idAt(position);
  const auto replacedPath = reference.pathAt(position);
  const std::string replacementHash(64, 'f');
  const MusicSelectBarId replacementId{
      directory.id.value + ":sha256:" + replacementHash};
  clearPhysicalDirectoryTrace();
  const auto loaded = loadMusicSelectPhysicalDirectory(repository, {}, directory,
      best, clears, temporary.path(), {"ALL", "ALL", "DURATION"}, 2);
  const auto provider = std::dynamic_pointer_cast<MusicSelectSqlSongs>(loaded.provider);
  assert(provider && provider->size() == 320 && provider->diagnostic().empty());
  assert(traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
  assert(traced("WHERE cm.path IN ("));
  assert(provider->at(0).id == reference.idAt(0));
  assert(provider->at(319).id == reference.idAt(319));
  assert(provider->indexOf(originalId) == position);
  auto database = openDatabase(repository.DatabasePath());
  assert(database);
  assert(execute(database.get(), "UPDATE chart_meta SET sha256='" +
      replacementHash + "' WHERE path='" + fspath_to_utf8(replacedPath) + "'"));
  assert(sqlite3_changes(database.get()) == 1);
  clearPhysicalDirectoryTrace();
  const auto &bar = provider->at(position);
  assert(traced("WHERE cm.path IN ("));
  assert(!bar.chart && !bar.selectable && !bar.presentation.exists);
  assert(bar.id != replacementId);
  assert(!provider->diagnostic().empty());
  assert(provider->indexOf(originalId) == position);
  assert(!provider->indexOf(replacementId));
}

void testPhysicalDirectoryStorageFailuresThrowAndRetry() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  auto record = chartMeta(temporary.path() / "songs");
  assert(session->InsertChartMeta(record));
  const auto directory = physicalDirectory(record.Folder);
  for (const auto *column : {"folder", "title", "stage_file"}) {
    clearPhysicalDirectoryTrace();
    deniedChartReadColumn = column;
    bool threw = false;
    try {
      (void)loadMusicSelectPhysicalDirectory(
          repository, {}, directory, {}, {}, temporary.path(), {}, 0);
    } catch (const std::runtime_error &error) {
      threw = true;
      assert(!std::string_view(error.what()).empty());
    }
    deniedChartReadColumn.clear();
    assert(threw);
    const auto retried = loadMusicSelectPhysicalDirectory(
        repository, {}, directory, {}, {}, temporary.path(), {}, 0);
    assert(retried.provider && retried.provider->size() == 1);
    assert(retried.provider->at(0).chart);
  }
  ChartRepository invalid(temporary.path());
  bool threw = false;
  try {
    (void)loadMusicSelectPhysicalDirectory(
        invalid, {}, directory, {}, {}, temporary.path(), {}, 0);
  } catch (const std::runtime_error &) {
    threw = true;
  }
  assert(threw);
}

void testPhysicalDirectoryAutoplayKeepsRawOrderHiddenAndWrongModeSongs() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  const auto root = temporary.path() / "songs";
  auto alpha = chartMeta(root);
  alpha.BmsPath = root / "alpha.bms";
  alpha.Title = "Alpha";
  alpha.KeyMode = 7;
  alpha.Preview = "preview.ogg";
  assert(session->InsertChartMeta(alpha));
  auto duplicate = alpha;
  duplicate.BmsPath = root / "duplicate.bms";
  duplicate.Title = "Zulu duplicate";
  assert(session->InsertChartMeta(duplicate));
  auto beta = chartMeta(root / "nested" / "leaf");
  beta.Title = "Beta";
  beta.SHA256.assign(64, 'b');
  beta.KeyMode = 14;
  assert(session->InsertChartMeta(beta));
  auto delta = chartMeta(root);
  delta.BmsPath = root / "delta.bms";
  delta.Title = "Delta";
  delta.KeyMode = 9;
  delta.SHA256.clear();
  delta.MD5.assign(32, 'd');
  assert(session->InsertChartMeta(delta));
  auto epsilon = delta;
  epsilon.BmsPath = root / "epsilon.bms";
  epsilon.Title = "Epsilon";
  epsilon.MD5.clear();
  assert(session->InsertChartMeta(epsilon));
  auto hidden = chartMeta(root);
  hidden.BmsPath = root / "hidden.bms";
  hidden.Title = "Gamma hidden";
  hidden.KeyMode = 7;
  hidden.SHA256.assign(64, 'c');
  assert(session->InsertChartMeta(hidden));
  assert(session->SetSongReviewFavorite(hidden.SHA256, 4));
  auto outside = alpha;
  outside.BmsPath = temporary.path() / "songs-other" / "outside.bms";
  outside.Folder = outside.BmsPath.parent_path();
  assert(session->InsertChartMeta(outside));
  auto database = openDatabase(repository.DatabasePath());
  assert(database);
  assert(execute(database.get(),
      "UPDATE chart_meta SET source_priority=100 WHERE path='" +
      outside.BmsPath.generic_string() + "'"));
  const auto directory = physicalDirectory(root);
  const auto filtered = loadMusicSelectPhysicalDirectory(
      repository, {}, directory, {}, {}, temporary.path(),
      {"7KEY", "ALL", "TITLE"}, 2);
  assert(filtered.provider && filtered.provider->size() == 1);
  clearPhysicalDirectoryTrace();
  const auto loaded = loadMusicSelectPhysicalDirectoryAutoplay(repository, directory, 2);
  assert(!loaded.provider);
  assert(loaded.children.size() == 4);
  const std::array expected{hidden.BmsPath, delta.BmsPath, beta.BmsPath, alpha.BmsPath};
  for (std::size_t position = 0; position < expected.size(); ++position) {
    const auto &bar = loaded.children[position];
    assert(bar.kind == skin::MusicSelectBarKind::Song);
    assert(bar.chart && bar.chart->meta.BmsPath == expected[position]);
    assert(bar.selectable && bar.presentation.exists);
    assert(!bar.score && !bar.rivalScore);
    assert(bar.replayExists == (std::array<bool, 4>{}));
    assert(bar.presentation.lamp == 0);
  }
  assert(loaded.children[0].chart->songReviewFavorite == 4);
  assert(loaded.children[1].id.value == directory.id.value + ":md5:" + delta.MD5);
  assert(loaded.children[2].chart->meta.KeyMode == 14);
  assert(loaded.children[3].id.value == directory.id.value + ":sha256:" + alpha.SHA256);
  assert(loaded.children[3].chart->meta.Preview == "preview.ogg");
  assert(physicalDirectoryPageSizes().empty());
  const auto raw = tracedStatementContaining("@recursive_folder");
  assert(!raw.empty() && raw.find("stage_file") != std::string::npos);
  assert(raw.find("preferred") == std::string::npos);
}

void testPhysicalDirectoryAutoplayCategoriesAndCancellation() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  const auto root = temporary.path() / "category";
  auto deep = chartMeta(root / "nested" / "song");
  deep.SHA256.clear();
  deep.MD5.clear();
  assert(session->InsertChartMeta(deep));
  clearPhysicalDirectoryTrace();
  const auto category = loadMusicSelectPhysicalDirectoryAutoplay(
      repository, physicalDirectory(root), 0);
  assert(category.children.empty() && !category.provider);
  assert(!traced("@recursive_folder"));
  const auto empty = loadMusicSelectPhysicalDirectoryAutoplay(
      repository, physicalDirectory(root / "missing"), 0);
  assert(empty.children.empty() && !empty.provider);
  const auto directory = physicalDirectory(root / "nested");
  const auto children = loadMusicSelectPhysicalDirectoryAutoplay(repository, directory, 0);
  assert(children.children.size() == 1 && !children.provider);
  assert(children.children.front().id.value == directory.id.value + ":path:" +
         deep.BmsPath.generic_string());
  for (const bool alreadyCancelled : {false, true}) {
    std::stop_source cancellation;
    if (alreadyCancelled) cancellation.request_stop();
    readCancellation = &cancellation;
    cancelReadSql = "@recursive_folder";
    cancelReadAfterRows = 0;
    bool threw = false;
    try {
      (void)loadMusicSelectPhysicalDirectoryAutoplay(
          repository, directory, 0, cancellation.get_token());
    } catch (const std::runtime_error &) {
      threw = true;
    }
    readCancellation = nullptr;
    cancelReadSql.clear();
    assert(threw && cancellation.stop_requested());
  }
  const auto retried = loadMusicSelectPhysicalDirectoryAutoplay(repository, directory, 0);
  assert(retried.children.size() == 1);
}

void testRawPhysicalFolderInventoryRestoresCategoryBranches() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto database = openDatabase(charts.DatabasePath());
  assert(database);
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,md5,sha256,source_priority) VALUES "
      "('/raw/a/song/one.bms','/raw/a/song','same','same',0),"
      "('/raw/z/song/copy.bms','/raw/z/song','same','same',3),"
      "('/raw/empty/song/two.bms','','empty','empty',0),"
      "('/raw/null/song/three.bms',NULL,'null','null',0),"
      "('/raw/overlap/song/four.bms','/raw/overlap/song','four','four',0),"
      "('/raw/overlap/song/five.bms','','five','five',0)"));
  assert(execute(database.get(),
      "INSERT INTO folder(path,date,adddate) VALUES "
      "('/raw/dated',123,456),('/raw/overlap/song',789,987)"));
  auto session = charts.OpenSession();
  assert(session);
  assert(session->SelectChartMetaFolders() == std::vector<std::filesystem::path>({
      "/raw/a/song", "/raw/overlap/song"}));
  auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 0);
  metadata.entries = {{.path = utf8_to_path_t("/raw")}};
  const auto children = MusicSelectRepositoryProjection::projectDirectoryFolders(metadata, "/raw");
  std::vector<std::filesystem::path> childPaths;
  for (const auto &child : children) childPaths.push_back(child.directoryPath);
  assert(childPaths == std::vector<std::filesystem::path>({
      "/raw/a", "/raw/dated", "/raw/empty", "/raw/null", "/raw/overlap", "/raw/z"}));
  assert(metadata.folders.size() == 6);
  assert(metadata.folders[0].dateSeconds == 123 && metadata.folders[0].addDateSeconds == 456);
  assert(metadata.folders[1].dateSeconds == 789 && metadata.folders[1].addDateSeconds == 987);
  MusicSelectRepositoryMetadata eagerMetadata;
  eagerMetadata.entries = metadata.entries;
  eagerMetadata.folders = session->SelectFolderRecords();
  ChartMetaQuery query;
  query.rawSongData = true;
  query.recursiveFolder = "/raw";
  std::vector<ChartMetaRecord> records;
  session->QueryChartMeta(query, records);
  assert(records.size() == 6);
  const auto eager = MusicSelectRepositoryProjection{}.project({
      .records = records, .metadata = &eagerMetadata});
  const auto *root = eager.find({"folder:" + fspath_to_utf8(
      std::filesystem::path("/raw").lexically_normal())});
  assert(root);
  std::vector<std::filesystem::path> eagerChildren;
  for (const auto &id : root->children) {
    const auto *child = eager.find(id);
    assert(child);
    eagerChildren.push_back(child->directoryPath);
  }
  std::ranges::sort(eagerChildren);
  assert(eagerChildren == childPaths);
}

void testOwnFolderProbeMatchesRecursiveWindowsDelimiters() {
  TempDirectory temporary;
  ChartRepository charts(temporary.path() / "chart.db");
  assert(charts.EnsureReady());
  auto database = openDatabase(charts.DatabasePath());
  assert(database);
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,md5,sha256) VALUES "
      "('C:\\library\\back\\song.bms','C:\\library\\back','back','back'),"
      "('C:/library/slash/song.bms','C:/library/slash','slash','slash'),"
      "('C:\\library\\null\\song.bms',NULL,'null','null')"));
  auto session = charts.OpenSession();
  assert(session);
  for (const auto *folder : {"C:/library/back", "C:/library/back/", R"(C:\library\back)",
                            R"(C:\library\back\)", "C:/library/slash", R"(C:\library\slash)",
                            R"(C:\library\slash\)", "C:/library/null"}) {
    ChartMetaQuery query;
    query.rawSongData = true;
    query.recursiveFolder = folder;
    std::vector<ChartMetaRecord> records;
    session->QueryChartMeta(query, records);
    assert(records.size() == 1);
    assert(session->HasChartMetaForFolderOrParentFolder(folder));
  }
  assert(!session->HasChartMetaForFolderOrParentFolder("C:/library/absent"));
  const auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 0);
  std::vector<std::string> childPaths;
  for (const auto &child : MusicSelectRepositoryProjection::projectDirectoryFolders(
           metadata, "C:/library")) {
    auto text = fspath_to_utf8(child.directoryPath);
    std::ranges::replace(text, '\\', '/');
    childPaths.push_back(text);
  }
  assert(childPaths == std::vector<std::string>({
      "C:/library/back", "C:/library/null", "C:/library/slash"}));
}

}

namespace {

void testPhysicalDirectoryPrimingInterruptsTheActiveRichBatch() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root);
  for (const int rowLimit : {1, 129}) {
    std::stop_source cancellation;
    readCancellation = &cancellation;
    cancelReadSql = "LIMIT @selector_limit OFFSET @selector_offset";
    cancelReadAfterRows = rowLimit;
    observedReadRows = 0;
    clearPhysicalDirectoryTrace();
    bool threw = false;
    try {
      (void)loadMusicSelectPhysicalDirectory(
          repository, {}, physicalDirectory(root), {}, {}, temporary.path(), {},
          0, cancellation.get_token());
    } catch (const std::runtime_error &) {
      threw = true;
    }
    readCancellation = nullptr;
    cancelReadSql.clear();
    assert(threw && cancellation.stop_requested());
    assert(observedReadRows == rowLimit);
    assert(physicalDirectoryPageSizes().size() == (rowLimit == 1 ? 1 : 2));
  }
  const auto retried = loadMusicSelectPhysicalDirectory(
      repository, {}, physicalDirectory(root), {}, {}, temporary.path(), {}, 0);
  assert(retried.provider && retried.provider->size() == 320);
  assert(retried.provider->at(159).chart);
}

}

namespace {

using BenchmarkClock = std::chrono::steady_clock;

void testPhysicalFolderStatisticsStreamWithoutRichRowsOrSorting() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root, 4096);
  auto session = repository.OpenSession();
  assert(session);
  FolderStatisticsSqlObservation observation;
  folderStatisticsSqlObservation = &observation;
  clearPhysicalDirectoryTrace();
  const auto status = MusicSelectRepositoryProjection::loadFolderStatus(
      *session, physicalDirectory(root), {});
  folderStatisticsSqlObservation = nullptr;
  assert(status.folderRankCounts[0] == 4096);
  assert(observation.statements == 1 && observation.rows == 4096);
  assert(observation.richRows == 0);
  assert(observation.maximumColumns <= 6 && observation.sorts == 0);
  assert(!traced("chart_favorites") && !traced("FROM review"));
  for (const auto *column : {"title", "md5", "stage_file", "difficulty",
                            "player", "total_notes", "length", "has_bga"}) {
    deniedChartReadColumn = column;
    const auto narrow = MusicSelectRepositoryProjection::loadFolderStatus(
        *session, physicalDirectory(root), {});
    assert(narrow.folderRankCounts[0] == 4096);
  }
  deniedChartReadColumn.clear();

  for (const bool cancelInClear : {false, true}) {
    std::stop_source cancellation;
    int scoreReads = 0;
    int clearReads = 0;
    observation = {};
    folderStatisticsSqlObservation = &observation;
    bool threw = false;
    try {
      (void)MusicSelectRepositoryProjection::loadFolderStatus(
          *session, physicalDirectory(root),
          {.scoreFor = [&](const bms_parser::ChartMeta &, int) {
             if (++scoreReads == 3 && !cancelInClear) cancellation.request_stop();
             return std::optional<ScoreBestSnapshot>{};
           },
           .clearFor = [&](const bms_parser::ChartMeta &, int) {
             if (++clearReads == 3 && cancelInClear) cancellation.request_stop();
             return kClearTypeHardClearRank;
           }}, cancellation.get_token());
    } catch (const std::runtime_error &) {
      threw = true;
    }
    folderStatisticsSqlObservation = nullptr;
    assert(threw && scoreReads == 3 && clearReads == (cancelInClear ? 3 : 2));
    assert(observation.rows == 3 && observation.sorts == 0);
  }
  assert(MusicSelectRepositoryProjection::loadFolderStatus(
      *session, physicalDirectory(root), {}).folderRankCounts[0] == 4096);
}

void testPhysicalFolderStatisticsMatchRawAggregationContracts() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto database = openDatabase(repository.DatabasePath());
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,sha256,keys,ln_mode,total_long_notes,"
      "total_backspin_notes,difficulty,md5) SELECT *, '' FROM (VALUES "
      "('library/a.bms','library','shared',7,0,3,0,1),"
      "('library/nested/copy.bms','library/nested','shared',7,0,3,0,5),"
      "('library/backspin.bms','','backspin',14,0,0,2,2),"
      "('library/fixed.bms',NULL,'fixed',24,3,1,0,3),"
      "('library/plain.bms','library','plain',5,0,0,0,0),"
      "('library/unknown.bms','library','',NULL,0,NULL,NULL,NULL),"
      "('library/empty.bms','library','',9,2,2,0,4),"
      "('','library','no-path',7,1,1,0,4),"
      "(NULL,'library','null-path',7,1,1,0,4),"
      "('library-other/out.bms','library-other','outside',7,1,1,0,4),"
      "('C:\\library\\song.bms','C:\\library','windows',48,1,1,0,4),"
      "('C:\\library\\nested\\song.bms',NULL,'windows',10,2,0,1,4),"
      "('/absolute/chart.bms','/absolute','absolute',7,0,1,0,4))"));
  assert(execute(database.get(),
      "INSERT INTO review(sha256,favorite) VALUES('shared',12),('',4)"));
  auto session = repository.OpenSession();
  assert(session);
  const auto scoreFor = [](const bms_parser::ChartMeta &meta, int selected) {
    const int mode = scoreLongNoteModeForClearLamp(meta, selected);
    if (meta.SHA256.empty() || meta.SHA256 == "plain") {
      return std::optional<ScoreBestSnapshot>{};
    }
    return std::optional<ScoreBestSnapshot>{{.score = mode * 100, .maxScore = 300,
                                            .clearType = kClearTypeFailedRank}};
  };
  const auto clearFor = [](const bms_parser::ChartMeta &meta, int selected) {
    if (meta.SHA256.empty()) return kNoClearTypeRank;
    const int mode = scoreLongNoteModeForClearLamp(meta, selected);
    return mode == 3 ? kClearTypeFullComboRank : kClearTypeHardClearRank;
  };
  for (const auto &root : std::vector<std::filesystem::path>{
           "library", "library/", "library/nested", "absent", "", "/",
           R"(C:\library)", "C:/library/"}) {
    const auto directory = physicalDirectory(root);
    auto records = MusicSelectRepositoryProjection::loadDirectoryRecords(
        *session, directory, 0);
    for (const auto *filter : {"ALL", "7KEY", "14KEY", "9KEY", "5KEY", "10KEY",
                               "24KEY", "48KEY", "SINGLE", "DOUBLE", "unknown"}) {
      for (int selected = 1; selected <= 3; ++selected) {
        MusicSelectRepositoryProjectionInput input{
            .records = records, .scoreFor = scoreFor, .clearFor = clearFor,
            .modeFilter = filter, .selectedLongNoteMode = selected};
        auto expected = directory;
        MusicSelectRepositoryProjection::updateFolderStatus(expected, input);
        const auto actual = MusicSelectRepositoryProjection::loadFolderStatus(
            *session, directory, input);
        assert(actual.folderLampCounts == expected.presentation.folderLampCounts);
        assert(actual.folderRankCounts == expected.presentation.folderRankCounts);
        assert(actual.lamp == expected.presentation.lamp);
        if (root == "library" && std::string_view(filter) == "7KEY") {
          assert(actual.folderRankCounts[9 * selected] == 2);
          assert(actual.folderLampCounts[selected == 3 ? 8 : 6] == 2);
          assert(actual.folderRankCounts[0] == 1);
        }
      }
    }
  }
}

void testSelectorAllCountSkipsPerHashReviewsOnlyWhenNoneAreHidden() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root, 4096);
  auto database = openDatabase(repository.DatabasePath());
  auto session = repository.OpenSession();
  assert(session);
  cancelReadSql = "SELECT COUNT(*) FROM (SELECT cm.sha256 FROM chart_meta cm";
  ChartSelectorQuery query{.recursiveFolder = root};
  assert(session->ResolveChartSelectorQuery(query) == 4096);
  const int unhiddenSteps = observedReadVmSteps;
  assert(unhiddenSteps > 0 && unhiddenSteps < 4096 * 35);
  assert(execute(database.get(),
      "INSERT INTO review(sha256,favorite) SELECT sha256, "
      "CASE WHEN rowid%2=0 THEN 3 ELSE NULL END FROM chart_meta"));
  assert(session->ResolveChartSelectorQuery(query) == 4096);
  assert(execute(database.get(), "UPDATE review SET favorite=4 WHERE rowid%10=0"));
  assert(session->ResolveChartSelectorQuery(query) == 3687);
  assert(observedReadVmSteps > unhiddenSteps);
  assert(execute(database.get(),
      "UPDATE chart_meta SET sha256='' WHERE rowid IN (1,2);"
      "UPDATE chart_meta SET sha256='duplicate' WHERE rowid IN (3,4);"
      "INSERT INTO review(sha256,favorite) VALUES('',8)"));
  assert(session->ResolveChartSelectorQuery(query) == 3684);
  assert(execute(database.get(), "DELETE FROM review"));
  assert(session->ResolveChartSelectorQuery(query) == 4094);
  const auto countSql = tracedStatementContaining(cancelReadSql);
  auto nullable = openDatabase(temporary.path() / "nullable.db");
  assert(execute(nullable.get(),
      "CREATE TABLE chart_meta(path TEXT,folder TEXT,sha256 TEXT,title TEXT);"
      "CREATE INDEX idx_chart_meta_selector_representative "
      "ON chart_meta(sha256,title COLLATE NOCASE,path,folder);"
      "CREATE TABLE review(sha256 TEXT PRIMARY KEY,favorite INTEGER);"
      "INSERT INTO chart_meta(path,folder,sha256) VALUES "
      "('/songs/a','/songs','same'),('/songs/b','/songs','same'),"
      "('/songs/c','/songs',''),('/songs/d','/songs',''),"
      "('/songs/e','/songs',NULL),('/songs/f','/songs',NULL)"));
  const auto nullableCount = [&] {
    SqliteStatementHandle statement;
    assert(prepareSqliteStatement(nullable.get(), countSql, statement) == SQLITE_OK);
    assert(sqlite3_bind_text(statement, sqlite3_bind_parameter_index(
        statement, "@recursive_folder"), "/songs", -1, SQLITE_STATIC) == SQLITE_OK);
    assert(sqlite3_step(statement) == SQLITE_ROW);
    return sqlite3_column_int(statement, 0);
  };
  assert(nullableCount() == 3);
  assert(execute(nullable.get(),
      "INSERT INTO review(sha256,favorite) VALUES(NULL,12),('same',NULL),('',3)"));
  assert(nullableCount() == 3);
  assert(execute(nullable.get(), "UPDATE review SET favorite=8 WHERE sha256=''"));
  assert(nullableCount() == 2);
  assert(execute(nullable.get(), "UPDATE review SET favorite=4 WHERE sha256='same'"));
  assert(nullableCount() == 1);
  assert(execute(database.get(),
      "INSERT INTO review(sha256,favorite) SELECT DISTINCT sha256,3 FROM chart_meta;"
      "INSERT INTO chart_meta(path,folder,sha256,md5) "
      "VALUES('/tiny/song.bms','/tiny','tiny-song','')"));
  query.recursiveFolder = "/tiny";
  assert(session->ResolveChartSelectorQuery(query) == 1);
  assert(observedReadVmSteps > 0 && observedReadVmSteps < 1000);
  cancelReadSql.clear();
}

struct FirstPageBenchmarkSample {
  double countMillis = 0;
  double firstPageMillis = 0;
  double wrapMillis = 0;
  double totalMillis = 0;
  std::size_t count = 0;
  std::size_t firstVisibleCount = 0;
};

struct BenchmarkSqlObservation {
  int connections = 0;
  std::vector<BenchmarkClock::time_point> richPageStarts;
};

BenchmarkSqlObservation *benchmarkSqlObservation = nullptr;

int traceBenchmarkStatement(unsigned, void *, void *rawStatement, void *) {
  const auto started = BenchmarkClock::now();
  auto *statement = static_cast<sqlite3_stmt *>(rawStatement);
  bool hasPath = false;
  bool hasStageFile = false;
  for (int column = 0; column < sqlite3_column_count(statement); ++column) {
    const std::string_view name = sqlite3_column_name(statement, column);
    hasPath = hasPath || name == "path";
    hasStageFile = hasStageFile || name == "stage_file";
  }
  if (hasPath && hasStageFile) {
    benchmarkSqlObservation->richPageStarts.push_back(started);
  }
  return 0;
}

int observeBenchmarkConnection(sqlite3 *database, char **,
                               const sqlite3_api_routines *) {
  ++benchmarkSqlObservation->connections;
  return sqlite3_trace_v2(database, SQLITE_TRACE_STMT,
                          traceBenchmarkStatement, nullptr);
}

class ScopedBenchmarkSqlObserver {
public:
  explicit ScopedBenchmarkSqlObserver(BenchmarkSqlObservation &observation) {
    assert(benchmarkSqlObservation == nullptr && connectionCount == nullptr);
    benchmarkSqlObservation = &observation;
    sqlite3_reset_auto_extension();
    if (sqlite3_auto_extension(reinterpret_cast<void (*)()>(
            observeBenchmarkConnection)) != SQLITE_OK) {
      benchmarkSqlObservation = nullptr;
      throw std::runtime_error("Unable to observe benchmark SQL");
    }
  }

  ~ScopedBenchmarkSqlObserver() {
    sqlite3_reset_auto_extension();
    benchmarkSqlObservation = nullptr;
  }
};

double benchmarkMillis(BenchmarkClock::time_point begin,
                        BenchmarkClock::time_point end) {
  return std::chrono::duration<double, std::milli>(end - begin).count();
}

FirstPageBenchmarkSample benchmarkFirstPage(
    std::string_view mode, ChartRepository &repository,
    const std::filesystem::path &root, const std::filesystem::path &replayRoot,
    const std::shared_ptr<const ScoreBestCache> &best,
    const std::shared_ptr<const ScoreClearRankCache> &clears) {
  constexpr std::size_t pageSize = 128;
  const auto directory = physicalDirectory(root);
  FirstPageBenchmarkSample sample;
  BenchmarkSqlObservation observation;
  ScopedBenchmarkSqlObserver observer(observation);
  const auto started = BenchmarkClock::now();
  if (mode == "main") {
    auto session = repository.OpenSession();
    if (!session) throw std::runtime_error("Unable to open benchmark session");
    ChartMetaQuery query;
    query.limit = pageSize;
    const int count = session->CountChartMeta(query);
    if (count <= 0) throw std::runtime_error("Benchmark count failed");
    sample.count = static_cast<std::size_t>(count);
    const auto counted = BenchmarkClock::now();
    std::vector<ChartMetaRecord> first;
    session->QueryChartMeta(query, first);
    const auto firstLoaded = BenchmarkClock::now();
    sample.firstVisibleCount = first.size();
    query.offset = static_cast<int>((sample.count - 1) / pageSize * pageSize);
    std::vector<ChartMetaRecord> wrapped;
    if (query.offset != 0) session->QueryChartMeta(query, wrapped);
    const auto finished = BenchmarkClock::now();
    if (first.size() != std::min(pageSize, sample.count) ||
        (query.offset != 0 && wrapped.size() != sample.count - query.offset)) {
      throw std::runtime_error("MainMenu benchmark returned an incomplete page");
    }
    sample.countMillis = benchmarkMillis(started, counted);
    sample.firstPageMillis = benchmarkMillis(counted, firstLoaded);
    sample.wrapMillis = benchmarkMillis(firstLoaded, finished);
    sample.totalMillis = benchmarkMillis(started, finished);
  } else {
    std::shared_ptr<MusicSelectRowProvider> provider;
    if (mode == "indexed") {
      auto opened = repository.OpenSession();
      if (!opened) throw std::runtime_error("Unable to open benchmark session");
      auto session = std::make_shared<ChartRepository::Session>(std::move(*opened));
      if (!session->HasChartMetaForFolderOrParentFolder(root)) {
        throw std::runtime_error("Benchmark folder probe failed");
      }
      MusicSelectRepositoryProjectionInput input;
      input.scoreFor = [best](const bms_parser::ChartMeta &meta, int mode) {
        return best->bestFor(meta, mode);
      };
      input.clearFor = [clears](const bms_parser::ChartMeta &meta, int mode) {
        return clears->bestRankFor(meta, mode);
      };
      input.replayExistsFor = [replayRoot](const ChartMetaRecord &record, int mode) {
        return musicSelectExistingChartReplaySlots(record, mode, replayRoot);
      };
      MusicSelectSongIndex index(directory.id.value);
      session->VisitChartMetaSelection(root, [&](const ChartMetaRecord &record) {
        index.add(record, input.scoreFor(record.meta, 0),
                  input.clearFor(record.meta, 0));
      });
      index.finish();
      index.configure("ALL", "ALL", "TITLE");
      auto indexed = std::make_shared<MusicSelectPagedSongs>(
          std::move(index),
          [session](std::span<const std::filesystem::path> paths) {
            return session->SelectChartMetaByPaths(paths);
          },
          [context = directory.id.value, input](const ChartMetaRecord &record) {
            return MusicSelectRepositoryProjection::projectSong(record, context, input);
          });
      if (indexed->size() != 0) {
        (void)indexed->at(0);
        (void)indexed->at(indexed->size() - 1);
      }
      if (!indexed->diagnostic().empty()) {
        throw std::runtime_error(indexed->diagnostic());
      }
      provider = std::move(indexed);
    } else {
      provider = loadMusicSelectPhysicalDirectory(
          repository, {}, directory, best, clears, replayRoot, {}, 0).provider;
    }
    const auto finished = BenchmarkClock::now();
    if (!provider || provider->size() == 0) {
      throw std::runtime_error("Selector benchmark returned no songs");
    }
    sample.count = provider->size();
    sample.firstVisibleCount = std::min(pageSize, sample.count);
    if (observation.richPageStarts.size() != (sample.count > pageSize ? 2 : 1)) {
      throw std::runtime_error("Selector benchmark did not execute bounded rich pages");
    }
    const auto firstStarted = observation.richPageStarts.front();
    const auto wrapStarted = observation.richPageStarts.size() == 2
        ? observation.richPageStarts.back() : finished;
    sample.countMillis = benchmarkMillis(started, firstStarted);
    sample.firstPageMillis = benchmarkMillis(firstStarted, wrapStarted);
    sample.wrapMillis = benchmarkMillis(wrapStarted, finished);
    sample.totalMillis = benchmarkMillis(started, finished);
    for (std::size_t position = 0; position < sample.firstVisibleCount; ++position) {
      if (!provider->at(position).chart) {
        throw std::runtime_error("Selector benchmark first page was not hydrated");
      }
    }
    if (!provider->at(sample.count - 1).chart) {
      throw std::runtime_error("Selector benchmark wrap page was not hydrated");
    }
  }
  if (observation.connections != 1) {
    throw std::runtime_error("Benchmark must open exactly one fresh SQLite connection");
  }
  return sample;
}

void printFirstPageBenchmark(std::string_view mode, std::string_view pass,
                             const FirstPageBenchmarkSample &sample) {
  std::cout << std::fixed << std::setprecision(3)
            << "mode=" << mode << " pass=" << pass
            << " count=" << sample.count
            << " first_visible=" << sample.firstVisibleCount
            << " count_prepare_ms=" << sample.countMillis
            << " first_page_ms=" << sample.firstPageMillis
            << " wrap_ms=" << sample.wrapMillis
            << " total_ms=" << sample.totalMillis << std::endl;
}

int runFirstPageBenchmark(int argc, char **argv) {
  if (argc != 4) throw std::invalid_argument(
      "Usage: chart_repository_tests --benchmark-first-page main|indexed|sql|all COUNT");
  const std::string mode = argv[2];
  if (mode != "main" && mode != "indexed" && mode != "sql" && mode != "all") {
    throw std::invalid_argument("Unknown first-page benchmark mode");
  }
  std::size_t parsed = 0;
  const auto requested = std::stoll(argv[3], &parsed);
  if (parsed != std::string_view(argv[3]).size() || requested <= 0 ||
      requested > std::numeric_limits<int>::max()) {
    throw std::invalid_argument("COUNT must be a positive SQLite page-range integer");
  }
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  if (!repository.EnsureReady()) throw std::runtime_error("Unable to seed benchmark DB");
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root, static_cast<int>(requested));
  {
    auto database = openDatabase(repository.DatabasePath());
    if (!database || !execute(database.get(),
        "UPDATE chart_meta SET title=printf('Song %010d', "
        "(rowid * 1103515245 + 12345) % 2147483647)")) {
      throw std::runtime_error("Unable to seed pseudorandom benchmark titles");
    }
  }
  const auto best = std::make_shared<const ScoreBestCache>();
  const auto clears = std::make_shared<const ScoreClearRankCache>();
  const std::vector<std::string> modes = mode == "all"
      ? std::vector<std::string>{"main", "indexed", "sql"}
      : std::vector<std::string>{mode};
  std::vector<std::vector<FirstPageBenchmarkSample>> samples(modes.size());
  std::cout << "SQLite first-page benchmark: same seeded DB; OS filesystem warm from seed; "
               "new SQLite connection each pass; six runs per mode; empty immutable score caches.\n"
               "count_prepare includes session open and count (indexed: full visitor/index/sort; "
               "sql: probe/resolve/count); selector page phases include SQL/decode/projectSong/"
               "replay existence checks; main pages are QueryChartMeta only; wrap aligned to 128.\n";
  for (int pass = 0; pass < 6; ++pass) {
    for (std::size_t modeIndex = 0; modeIndex < modes.size(); ++modeIndex) {
      auto sample = benchmarkFirstPage(modes[modeIndex], repository, root,
                                        temporary.path() / "profile", best, clears);
      if (sample.count != static_cast<std::size_t>(requested)) {
        throw std::runtime_error("Benchmark modes must select the entire identical dataset");
      }
      samples[modeIndex].push_back(sample);
      printFirstPageBenchmark(modes[modeIndex],
          pass == 0 ? "first" : "warm-" + std::to_string(pass), sample);
    }
  }
  for (std::size_t modeIndex = 0; modeIndex < modes.size(); ++modeIndex) {
    auto median = samples[modeIndex].front();
    for (auto member : {&FirstPageBenchmarkSample::countMillis,
                        &FirstPageBenchmarkSample::firstPageMillis,
                        &FirstPageBenchmarkSample::wrapMillis,
                        &FirstPageBenchmarkSample::totalMillis}) {
      std::vector<double> values;
      for (std::size_t pass = 1; pass < samples[modeIndex].size(); ++pass) {
        values.push_back(samples[modeIndex][pass].*member);
      }
      std::ranges::sort(values);
      median.*member = values[values.size() / 2];
    }
    printFirstPageBenchmark(modes[modeIndex], "warm-median-5", median);
  }
  return 0;
}

}

void testSelectorQueryRejectsStaleSnapshots() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root);
  auto session = repository.OpenSession();
  assert(session);
  ChartSelectorQuery query{.recursiveFolder = root};
  assert(session->ResolveChartSelectorQuery(query) == 320);
  auto other = openDatabase(repository.DatabasePath());
  assert(execute(other.get(), "UPDATE chart_meta SET title='Changed title' "
      "WHERE sha256='" + physicalChartHash(160) + "'"));
  const auto rejected = [](auto operation) {
    bool threw = false;
    try { operation(); } catch (const std::runtime_error &) { threw = true; }
    assert(threw);
  };
  rejected([&] { session->SelectChartSelectorPage(query, 128, 128); });
  rejected([&] {
    session->FindChartSelectorIndex(query, "sha256:" + physicalChartHash(160));
  });
  assert(session->ResolveChartSelectorQuery(query) == 320);
  assert(session->SelectChartSelectorPage(query, 128, 128).size() == 128);
  assert(session->SetSongReviewFavorite(physicalChartHash(160), 4));
  rejected([&] { session->SelectChartSelectorPage(query, 128, 128); });
  assert(session->ResolveChartSelectorQuery(query) == 319);
  assert(session->SelectChartSelectorPage(query, 128, 128).size() == 128);
}

void testSelectorPathIdentityUsesNormalizedStoredAliases() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  auto database = openDatabase(repository.DatabasePath());
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,sha256,md5,title) VALUES ('" +
      fspath_to_utf8(root / "alias" / ".." / "song.bms") + "','" +
      fspath_to_utf8(root) + "','','','Song')"));
  auto session = repository.OpenSession();
  assert(session);
  ChartSelectorQuery query{.recursiveFolder = root};
  assert(session->ResolveChartSelectorQuery(query) == 1);
  const auto records = session->SelectChartSelectorPage(query, 0, 1);
  assert(records.size() == 1);
  const auto identity = "path:" +
      fspath_to_utf8(records.front().meta.BmsPath.lexically_normal());
  const auto found = session->FindChartSelectorIndex(query, identity);
  assert(found && *found == 0);
}

void testSearchProviderBoundsAndSnapshotRecovery() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root, 4096);
  const MusicSelectBar search{.id = {"search:Song"},
      .kind = skin::MusicSelectBarKind::SearchWord, .title = "Search : 'Song'",
      .sortable = true, .childrenLoaded = false};
  FolderStatisticsSqlObservation observation;
  folderStatisticsSqlObservation = &observation;
  clearPhysicalDirectoryTrace();
  auto loaded = loadMusicSelectPhysicalDirectory(repository, {}, search, {}, {},
                                                  temporary.path(), {}, 0);
  folderStatisticsSqlObservation = nullptr;
  assert(loaded.provider && loaded.provider->size() == 4096);
  assert(observation.richRows <= 256 && observation.statements <= 6);
  assert(physicalDirectoryPages.size() == 2);
  for (const auto &page : physicalDirectoryPages) {
    assert(page.limit <= 128 && page.rows <= 128);
  }
  auto session = repository.OpenSession();
  std::vector<ChartMetaRecord> raw;
  session->QueryChartMeta({.keyword = "Song"}, raw);
  const std::array<MusicSelectSearchSource, 1> searches{{{"Song", raw}}};
  MusicSelectBarManager eager(MusicSelectRepositoryProjection{}.project({.searches = searches}));
  assert(eager.open(search.id));
  const auto expected = eager.readView();
  clearPhysicalDirectoryTrace();
  for (const auto position : {std::size_t{0}, std::size_t{2048}, std::size_t{4095}}) {
    assert(loaded.provider->at(position).id == expected.rowAt(position).id);
    assert(loaded.provider->indexOf(expected.rowAt(position).id) == position);
  }
  assert(physicalDirectoryPages.size() == 1 && physicalDirectoryPages.front().rows == 128);
  auto other = openDatabase(repository.DatabasePath());
  assert(execute(other.get(), "UPDATE chart_meta SET title='Elsewhere' WHERE sha256='" +
      physicalChartHash(160) + "'"));
  assert(!loaded.provider->at(1024).chart && !loaded.provider->diagnostic().empty());
  const auto failedPages = physicalDirectoryPages.size();
  for (int frame = 0; frame < 100; ++frame) (void)loaded.provider->at(1024);
  assert(physicalDirectoryPages.size() == failedPages);
  const auto retained = loaded.provider;
  loaded = loadMusicSelectPhysicalDirectory(repository, {}, search, {}, {},
                                             temporary.path(), {}, 0);
  assert(loaded.provider->size() == 4095 && loaded.provider->at(1024).chart);
  assert(!retained->at(1024).chart);
}

void testSearchDurationFallbackAndCancellationKeepKeywordRestriction() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  seedPhysicalDirectoryPages(repository, temporary.path() / "songs", 320);
  auto database = openDatabase(repository.DatabasePath());
  assert(execute(database.get(), "UPDATE chart_meta SET genre='outside',"
      "total_long_notes=0,total_backspin_notes=0;"
      "UPDATE chart_meta SET genre='needle' WHERE rowid<=3"));
  const MusicSelectBar search{.id = {"search:needle"},
      .kind = skin::MusicSelectBarKind::SearchWord, .childrenLoaded = false};
  auto scores = std::make_shared<ScoreBestCache>();
  const std::array<std::int64_t, 3> durations{
      0, 1, static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1};
  for (std::size_t position = 0; position < durations.size(); ++position) {
    scores->scoreBySha256[physicalChartHash(position + 1)].snapshots[0] = {
        .averageJudgeMicros = durations[position]};
  }
  auto session = repository.OpenSession();
  std::vector<ChartMetaRecord> raw;
  session->QueryChartMeta({.keyword = "needle"}, raw);
  assert(raw.size() == 3);
  MusicSelectSongIndex expected(search.id.value);
  for (const auto &record : raw) {
    expected.add(record, scores->bestFor(record.meta, 0), kNoClearTypeRank);
  }
  expected.finish();
  expected.configure("ALL", "ALL", "DURATION");
  clearPhysicalDirectoryTrace();
  const auto loaded = loadMusicSelectPhysicalDirectory(repository, {}, search, scores, {},
      temporary.path(), {.sortId = "DURATION"}, 0);
  assert(loaded.provider && loaded.provider->size() == 3);
  assert(traced("SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist"));
  for (std::size_t position = 0; position < 3; ++position) {
    const auto &bar = loaded.provider->at(position);
    assert(bar.id == expected.idAt(position) && bar.chart->meta.Genre == "needle");
    assert(loaded.provider->indexOf(bar.id) == position);
  }
  assert(!loaded.provider->indexOf({"search:needle:sha256:" + physicalChartHash(4)}));
  for (const auto target : {"SELECT COUNT(*)", "SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist",
                            "WHERE cm.path IN (", "LIMIT @selector_limit OFFSET @selector_offset"}) {
    std::stop_source cancellation;
    readCancellation = &cancellation;
    cancelReadSql = target;
    cancelReadAfterRows = 0;
    observedReadRows = 0;
    bool threw = false;
    try {
      const bool regular = std::string_view(target).starts_with("LIMIT");
      (void)loadMusicSelectPhysicalDirectory(repository, {}, search, scores, {},
          temporary.path(), {.sortId = regular ? "TITLE" : "DURATION"}, 0,
          cancellation.get_token());
    } catch (const std::runtime_error &) { threw = true; }
    readCancellation = nullptr;
    cancelReadSql.clear();
    assert(threw && cancellation.stop_requested());
  }
  const auto retried = loadMusicSelectPhysicalDirectory(repository, {}, search, scores, {},
      temporary.path(), {.sortId = "DURATION"}, 0);
  assert(retried.provider && retried.provider->size() == 3 && retried.provider->at(1).chart);
}

void testSearchStatisticsAvoidRichRowsAndAutoplayKeepsRawMatches() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  seedPhysicalDirectoryPages(repository, temporary.path() / "songs", 4096);
  auto session = repository.OpenSession();
  auto database = openDatabase(repository.DatabasePath());
  assert(execute(database.get(), "UPDATE chart_meta SET genre='needle';"
      "UPDATE chart_meta SET genre=NULL WHERE rowid=1;"
      "UPDATE chart_meta SET genre='outside' WHERE rowid=2;"
      "INSERT INTO review(sha256,favorite) SELECT sha256,8 FROM chart_meta"));
  const MusicSelectBar search{.id = {"search:needle"},
      .kind = skin::MusicSelectBarKind::SearchWord, .childrenLoaded = false};
  FolderStatisticsSqlObservation observation;
  folderStatisticsSqlObservation = &observation;
  const auto status = MusicSelectRepositoryProjection::loadFolderStatus(*session, search, {});
  folderStatisticsSqlObservation = nullptr;
  assert(status.folderRankCounts[0] == 4094);
  assert(observation.statements == 1 && observation.richRows == 0 &&
         observation.maximumColumns <= 6 && observation.sorts == 0);
  const auto autoplay = loadMusicSelectPhysicalDirectoryAutoplay(repository, search, 0);
  assert(autoplay.children.size() == 4094 && autoplay.children.front().chart);
  for (const auto &bar : autoplay.children) {
    assert(bar.chart->meta.Genre == "needle" && bar.chart->songReviewFavorite == 8);
  }
}

void testScopedScanReadsOnlyRequestedPaths() {
  TempDirectory temporary;
  std::atomic<int> connections{0};
  ScopedConnectionObserver observer(connections);
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  const auto root = temporary.path() / "songs";
  seedPhysicalDirectoryPages(repository, root, 3000);
  auto database = openDatabase(repository.DatabasePath());
  const auto scope = root / "small_%";
  const auto key = scope.generic_string();
  assert(execute(database.get(),
      "UPDATE chart_meta SET path='" + key + "/a.bms', source_priority=0, source_archive_size=0 WHERE rowid=1;"
      "UPDATE chart_meta SET path='" + key + "/nested/b.bms', has_document=0, source_archive_size=0 WHERE rowid=2;"
      "UPDATE chart_meta SET path='" + key + "neighbor/c.bms', source_priority=0 WHERE rowid=3;"
      "UPDATE chart_meta SET source_priority=1, source_archive_size=0 WHERE rowid=4;"
      "UPDATE chart_meta SET source_priority=0, source_archive_size=4294967296 WHERE rowid=5;"
      "INSERT INTO solid_archives(path) VALUES('" + key + "/nested/pack.zip'),('" + key + "neighbor/pack.zip')"));
  auto session = repository.OpenSession();
  const std::vector<std::filesystem::path> roots{scope, scope / "nested", scope};
  scopedScanFullSteps = scopedScanVmSteps = 0; observingScopedScan = true;
  const auto rows = session->LoadScanReconcileIdentities(roots);
  observingScopedScan = false;
  assert(scopedScanFullSteps == 0 && scopedScanVmSteps > 0 && scopedScanVmSteps < 200);
  assert(rows.size() == 2 && rows[0].path != rows[1].path);
  for (const auto &row : rows) {
    assert(row.hasDocument == (row.path == scope / "a.bms"));
    assert(row.needsSourcePreferenceRefresh == (row.path == scope / "nested/b.bms"));
  }
  const auto snapshot = session->LoadScanSnapshot(ChartScanSnapshotLoad::Reconcile, roots);
  assert(snapshot.charts.empty() && snapshot.solidArchives.size() == 1);
  const auto exact = session->LoadScanReconcileIdentities({scope / "a.bms"});
  assert(exact.size() == 1 && exact.front().path == scope / "a.bms");
  assert(session->LoadScanReconcileIdentities({root / "missing"}).empty());
  const auto allRows = session->LoadScanReconcileIdentities();
  assert(allRows.size() == 3000);
  // Only a.bms has both ordinary-source values set to zero. NULLs and
  // nonzero values in either column require refresh, including 64-bit sizes.
  for (const auto &row : allRows) {
    assert(row.needsSourcePreferenceRefresh == (row.path != scope / "a.bms"));
  }
  const auto sibling = std::filesystem::path(key + "-extra");
  assert(execute(database.get(), "UPDATE chart_meta SET path='" + sibling.generic_string() + "/c.bms' WHERE rowid=4;"
      "INSERT INTO solid_archives(path) VALUES('" + sibling.generic_string() + "/pack.zip');"
      "INSERT INTO archive_scan_cache(path,solid,chart_count) VALUES('" + key + "/nested/pack.zip',1,2),('" +
          sibling.generic_string() + "/pack.zip',1,1)"));
  // The sibling sorts between the ancestor and its descendant; all retained
  // ancestors must still suppress overlapping range queries.
  const std::vector<std::filesystem::path> interleaved{scope / "nested", sibling, scope, scope};
  const auto uniqueRows = session->LoadScanReconcileIdentities(interleaved);
  std::set<std::filesystem::path> uniquePaths;
  for (const auto &row : uniqueRows) uniquePaths.insert(row.path);
  assert(uniqueRows.size() == 3 && uniquePaths.size() == uniqueRows.size());
  const auto uniqueSnapshot = session->LoadScanSnapshot(ChartScanSnapshotLoad::Reconcile, interleaved);
  assert(uniqueSnapshot.solidArchives.size() == 2 && uniqueSnapshot.archiveCache.size() == 2);
}

void testScratchlessTableMembership() {
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  assert(repository.EnsureReady());
  AppSettings settings;
  difficulty_table::Document table;
  table.name = "Aery fixture";
  table.symbol = "A";
  table.sourceUrl = settings.scratchless5K.tableUrls.front();
  table.charts = {{.level = "1", .md5 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"},
                  {.level = "2", .sha256 = std::string(64, 'b')}};
  {
    auto session = repository.OpenSession();
    assert(session && session->ReplaceDifficultyTable(table));
  }
  for (int mode : {5, 7}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = mode;
    assert(gameplay::presentationKeyMode(chart, settings, repository) == mode);
    chart.Meta.MD5 = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    assert(gameplay::presentationKeyMode(chart, settings, repository) ==
           (mode == 5 ? -mode : mode));
    if (mode == 7) settings.scratchless7K.tableUrls.push_back(table.sourceUrl);
    assert(gameplay::presentationKeyMode(chart, settings, repository) == -mode);
    chart.Meta.MD5.clear();
    chart.Meta.SHA256 = std::string(64, 'B');
    assert(gameplay::presentationKeyMode(chart, settings, repository) == -mode);
    chart.Meta.TotalScratchNotes = 1;
    assert(gameplay::presentationKeyMode(chart, settings, repository) == mode);
    chart.Meta.TotalScratchNotes = 0;
    auto *measure = new bms_parser::Measure;
    auto *timeline = new bms_parser::TimeLine(16, false);
    timeline->SetInvisibleNote(7, new bms_parser::Note(1));
    measure->TimeLines.push_back(timeline);
    chart.Measures.push_back(measure);
    // Invisible scratch keysounds do not override scratchless table membership.
    assert(gameplay::presentationKeyMode(chart, settings, repository) == -mode);
    delete timeline->InvisibleNotes[7];
    timeline->InvisibleNotes[7] = nullptr;
    chart.Meta.IsDP = true;
    assert(gameplay::presentationKeyMode(chart, settings, repository) == mode);
    chart.Meta.IsDP = false;
    settings.scratchlessForKeyMode(mode).mode = AppSettings::ScratchlessMode::Disabled;
    assert(gameplay::presentationKeyMode(chart, settings, repository) == mode);
    settings.scratchlessForKeyMode(mode).mode = AppSettings::ScratchlessMode::Enabled;
    chart.Meta.SHA256.clear();
    assert(gameplay::presentationKeyMode(chart, settings, repository) == -mode);
    settings.scratchlessForKeyMode(mode).mode = AppSettings::ScratchlessMode::SelectedTables;
  }
  auto session = repository.OpenSession();
  bms_parser::ChartMeta meta;
  assert(session->DifficultyTableSourcesForChart(meta).empty());
  meta.MD5 = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  assert(session->DifficultyTableSourcesForChart(meta) ==
         std::vector<std::string>{table.sourceUrl});
  table.name = "Second table";
  table.sourceUrl = "https://example.com/second.json";
  assert(session->ReplaceDifficultyTable(table));
  assert(session->DifficultyTableSourcesForChart(meta).size() == 2);
  table.charts.clear();
  assert(session->ReplaceDifficultyTable(table));
  assert(session->DifficultyTableSourcesForChart(meta).size() == 1);
  for (const auto &installed : session->SelectDifficultyTables())
    assert(session->DeleteDifficultyTable(installed.id));
  assert(session->DifficultyTableSourcesForChart(meta).empty());
}

void testScratchlessCourseOnlyMembership() {
  TempDirectory temp;
  ChartRepository repository(temp.path() / "chart.db");
  assert(repository.EnsureReady());
  AppSettings settings;
  difficulty_table::Document table;
  table.name = "Course-only scratchless fixture";
  table.symbol = "C";
  table.sourceUrl = settings.scratchless5K.tableUrls.front();
  const std::string md5(32, 'c');
  const std::string sha256(64, 'd');
  table.courses = {{.name = "Grade", .charts = {{.md5 = md5}, {.sha256 = sha256}}}};
  {
    auto session = repository.OpenSession();
    assert(session && session->ReplaceDifficultyTable(table));
    bms_parser::ChartMeta meta;
    meta.MD5 = md5;
    assert(session->DifficultyTableSourcesForChart(meta) ==
           std::vector<std::string>{table.sourceUrl});
    meta.MD5.clear();
    meta.SHA256 = sha256;
    assert(session->DifficultyTableSourcesForChart(meta) ==
           std::vector<std::string>{table.sourceUrl});
  }
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 5;
  chart.Meta.MD5 = md5;
  assert(gameplay::presentationKeyMode(chart, settings, repository) == -5);
  auto session = repository.OpenSession();
  table.charts = {{.md5 = md5}, {.sha256 = sha256}};
  assert(session->ReplaceDifficultyTable(table));
  assert(session->DifficultyTableSourcesForChart(chart.Meta).size() == 1);
  assert(session->DeleteDifficultyTable(session->SelectDifficultyTables().front().id));
  assert(session->DifficultyTableSourcesForChart(chart.Meta).empty());
}

void testScratchlessMembershipWhileAnotherConnectionWrites() {
  TempDirectory temp;
  const auto path = temp.path() / "chart.db";
  ChartRepository repository(path);
  assert(repository.EnsureReady());
  auto session = repository.OpenSession();
  assert(session);
  difficulty_table::Document table;
  table.name = "Concurrent membership";
  table.symbol = "C";
  table.sourceUrl = "https://example.test/table.json";
  const std::string md5(32, 'e');
  table.charts = {{.level = "2", .md5 = std::string(32, 'E')}};
  table.courses = {{.name = "Grade", .charts = {{.md5 = md5}}}};
  assert(session->ReplaceDifficultyTable(table));
  auto writer = openDatabase(path);
  assert(writer);
  // Pending course metadata repair must not turn a membership read into a write.
  assert(execute(writer.get(), "UPDATE difficulty_courses SET course_key = ''"));
  assert(execute(writer.get(), "BEGIN IMMEDIATE"));
  bms_parser::ChartMeta meta;
  meta.MD5 = md5;
  assert(session->DifficultyTableSourcesForChart(meta) ==
         std::vector<std::string>{table.sourceUrl});
  assert(session->DifficultyTableLabelsForChart(meta) == "C2");
  const auto tables = session->SelectDifficultyTables();
  assert(tables.size() == 1);
  const ChartMetaQuery query{.tableId = tables.front().id};
  assert(session->CountChartMeta(query) == 1);
  std::vector<ChartMetaRecord> entries;
  session->QueryChartMeta(query, entries);
  assert(entries.size() == 1 && entries.front().difficultyTableLabels == "C2");
  assert(execute(writer.get(), "ROLLBACK"));

  // The same chart may have different labels in another library. Switching
  // between open sessions must also reflect a committed table update.
  ChartRepository other(temp.path() / "other.db");
  auto second = other.OpenSession();
  table.symbol = "S";
  assert(second && second->ReplaceDifficultyTable(table));
  assert(second->DifficultyTableLabelsForChart(meta) == "S2");
  assert(session->DifficultyTableLabelsForChart(meta) == "C2");
  assert(execute(writer.get(), "UPDATE difficulty_table_entries SET level = '3'"));
  assert(session->DifficultyTableLabelsForChart(meta) == "C3");
}

void testAssignmentCandidateQueries() {
  TempDirectory temporary;
  ChartRepository repository(temporary.path() / "chart.db");
  assert(repository.EnsureReady());
  auto database = openDatabase(repository.DatabasePath());
  assert(execute(database.get(),
      "INSERT INTO chart_meta(path,folder,sha256,title,keys,md5) VALUES"
      "('library/a.bms','library','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa','Alpha',14,''),"
      "('library/b.bms','library','bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb','Beta',14,''),"
      "('library/c.bms','library','cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc','Sticky',14,''),"
      "('library/d.bms','library','dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd','Unrelated',14,'');"
      "INSERT INTO difficulty_tables(id,name,symbol,source_url) VALUES(1,'Table','T','table');"
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,md5,title,sort_order) VALUES"
      "(1,'0','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa','','Alpha',0),(1,'0','bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb','','Beta',1),(1,'1','aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa','','Alpha',0),(1,'','bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb','','Beta',0);"));
  assert(execute(database.get(), "UPDATE chart_meta SET subtitle='', artist='', sub_artist='', genre=''"));
  auto session = repository.OpenSession();
  assert(session);
  kombo::Day day;
  day.assignments.push_back({.requirement={.id="one", .levels={{"table","0",""},{"table","1",""}}}});
  day.assignments[0].chartProgress["cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"] = {};
  const auto metadata = MusicSelectRepositoryProjection::loadMetadata(*session, 1);
  const auto candidates = loadMusicSelectAssignmentCharts(*session, metadata, day, 1);
  assert(candidates.size() == 3); // Selected levels plus sticky, never unrelated library rows.
  assert(candidates[0].record.meta.SHA256 == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" && candidates[0].levels.size() == 2);
  assert(candidates[2].record.meta.SHA256 == "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc" && candidates[2].levels.empty());
  auto unnamed = day;
  unnamed.assignments[0].requirement.levels = {{"table", "", ""}};
  unnamed.assignments[0].chartProgress.clear();
  const auto unnamedCharts = loadMusicSelectAssignmentCharts(*session, metadata, unnamed, 1);
  assert(unnamedCharts.size() == 1 && unnamedCharts[0].record.meta.SHA256 == std::string(64, 'b'));
  ChartMetaQuery query;
  query.allowedSha256 = std::vector<std::string>{"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"};
  std::vector<ChartMetaRecord> rows;
  session->QueryChartMeta(query, rows);
  assert(rows.size() == 2 && session->CountChartMeta(query) == 2);
  assert(session->FindChartMetaIndex(query, "library/d.bms") == -1);
  const auto random = session->RandomChartMetaIndices(query, {}, {});
  assert(random[0] >= 0 && random[0] < 2 && random[1] >= 0 && random[1] < 2);
  query.keyword = "Sticky";
  rows.clear(); session->QueryChartMeta(query, rows);
  assert(rows.size() == 1 && rows[0].meta.SHA256 == "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc");
  query.keyword.clear(); query.limit = 1; query.offset = 1;
  rows.clear(); session->QueryChartMeta(query, rows);
  assert(rows.size() == 1);
  query.limit = 0; query.offset = 0;
  // Recap ranges query table entries, including uninstalled SHA-256 rows;
  // the recap then intersects these memberships with its recorded hashes.
  assert(execute(database.get(),
      "INSERT INTO difficulty_tables(id,name,symbol,source_url) VALUES(2,'Second','S','second');"
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,md5,title,sort_order) VALUES"
      "(2,'10','cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc','','Sticky',0),"
      "(2,'10','eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee','','Removed',1);"));
  query.allowedSha256 = std::vector<std::string>{std::string(64,'a'),std::string(64,'c'),std::string(64,'e')};
  query.tableId = 1; query.tableLevel = "0"; query.exactTableLevel = true;
  rows.clear(); session->QueryChartMeta(query,rows);
  assert(rows.size()==1 && rows[0].meta.SHA256==std::string(64,'a'));
  query.allowedSha256.reset();
  query.tableId = 2; query.tableLevel = "10";
  rows.clear(); session->QueryChartMeta(query,rows);
  assert(rows.size()==2);
  assert(std::any_of(rows.begin(),rows.end(),[](const auto &r) { return r.meta.SHA256==std::string(64,'e'); }));
  query.tableLevel = "2";
  rows.clear(); session->QueryChartMeta(query,rows);
  assert(rows.empty()); // Exact levels, not a numeric/textual approximation.
  query.tableId = 0; query.tableLevel.clear(); query.exactTableLevel = false;
  query.allowedSha256 = std::vector<std::string>{};
  rows.clear(); session->QueryChartMeta(query, rows);
  assert(rows.empty() && session->CountChartMeta(query) == 0);
  const auto emptyRandom = session->RandomChartMetaIndices(query, {}, {});
  assert((emptyRandom == std::array<int, 3>{-1, -1, -1}));
}

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--assignment-folder-test") {
    testAssignmentCandidateQueries(); return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--scoped-scan-test") {
    testScopedScanReadsOnlyRequestedPaths(); return 0;
  }

  if (argc == 2 && std::string_view(argv[1]) == "--unicode-archive-test") {
    try {
      testUnicodeSolidArchiveNameSurvivesScanAndBrowsing();
      return 0;
    } catch (const std::exception &error) {
      std::cerr << "Unicode solid archive regression: " << error.what() << '\n';
      return 1;
    }
  }
  if (argc == 2 && std::string_view(argv[1]) == "--course-lookup-test") {
    testCourseFallbackLookupUsesHashIndexes();
    testChartQueryBehaviorMatrix();
    testDifficultyEntryDownloadUrlsFollowTheirSourceRows();
    return 0;
  }
  testScopedScanReadsOnlyRequestedPaths();
  testScratchlessCourseOnlyMembership();
  testScratchlessMembershipWhileAnotherConnectionWrites();
  testScratchlessTableMembership();
  if (argc > 1) {
    try {
      if (argc == 2 && std::string_view(argv[1]) == "--search-paging-tests") {
        testSearchProviderBoundsAndSnapshotRecovery();
        testSearchDurationFallbackAndCancellationKeepKeywordRestriction();
        testSearchStatisticsAvoidRichRowsAndAutoplayKeepsRawMatches();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--duration-compat-test") {
        testPhysicalDirectoryDurationOverflowMatchesLegacyIndex();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--duration-stale-identity-test") {
        testPhysicalDirectoryDurationFallbackRejectsReplacedIdentity();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--sql-snapshot-tests") {
        testSelectorQueryRejectsStaleSnapshots();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--sql-path-identity-test") {
        testSelectorPathIdentityUsesNormalizedStoredAliases();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--physical-folder-stats-test") {
        testPhysicalFolderStatisticsStreamWithoutRichRowsOrSorting();
        testPhysicalFolderStatisticsMatchRawAggregationContracts();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--selector-count-guard-test") {
        testSelectorAllCountSkipsPerHashReviewsOnlyWhenNoneAreHidden();
        return 0;
      }
      if (argc == 2 && std::string_view(argv[1]) == "--session-ownership-test") {
        testSessionConstructionFailuresCloseTheConnection();
        return 0;
      }
      if (std::string_view(argv[1]) != "--benchmark-first-page") {
        throw std::invalid_argument("Unknown chart repository test argument");
      }
      return runFirstPageBenchmark(argc, argv);
    } catch (const std::exception &error) {
      std::cerr << error.what() << '\n';
      return 1;
    }
  }
  testAssignmentCandidateQueries();
  testCourseFallbackLookupUsesHashIndexes();
  testEmptyCourseGroupAndLevelRemainDistinctFromWholeTable();
  testTableStageQueryCountAndRootMetadataReuse();
  testPhysicalDirectoryScoreFilteredRandomSelection();
  testPhysicalDirectoryFirstPageDoesNotVisitWholeFolder();
  testSearchProviderBoundsAndSnapshotRecovery();
  testSearchDurationFallbackAndCancellationKeepKeywordRestriction();
  testSearchStatisticsAvoidRichRowsAndAutoplayKeepsRawMatches();
  testPhysicalFolderStatisticsStreamWithoutRichRowsOrSorting();
  testPhysicalFolderStatisticsMatchRawAggregationContracts();
  testSelectorAllCountSkipsPerHashReviewsOnlyWhenNoneAreHidden();
  testSelectorQueryRejectsStaleSnapshots();
  testSelectorPathIdentityUsesNormalizedStoredAliases();
  testPhysicalDirectoryDurationOverflowMatchesLegacyIndex();
  testPhysicalDirectoryDurationFallbackRejectsReplacedIdentity();
  testPhysicalDirectoryPrimingInterruptsTheActiveRichBatch();
  testRawPhysicalFolderInventoryRestoresCategoryBranches();
  testOwnFolderProbeMatchesRecursiveWindowsDelimiters();
  testPhysicalDirectoryCategoriesAndEmptyFoldersUseOnlyMetadata();
  testPhysicalDirectoryOwnAndMixedSongsMatchRawSubtree();
  testPhysicalDirectoryPagesOwnWorkerSessionAndRichProjectionInputs();
  testPhysicalDirectoryCancellationAcrossProbeCountAndPriming();
  testPhysicalDirectoryStorageFailuresThrowAndRetry();
  testPhysicalDirectoryAutoplayKeepsRawOrderHiddenAndWrongModeSongs();
  testPhysicalDirectoryAutoplayCategoriesAndCancellation();
  testStreamingSelectionMatchesRawRowsWithNarrowPayload();
  testOwnOrImmediateChildFolderProbe();
  testStreamingSelectionFailuresThrowAndReleaseStatement();
  testDirectoryRecordsIncludeDirectChartsAndRawDescendants();
  testMetadataFolderMergePreservesNormalizedDuplicatesAndScales();
  testRawExactFolderKeepsNonpreferredDuplicate();
  testStorageSourceRevisionIncludesSecondaryCharts();
  testScanBatchCommitAndRollback();
  testScanBatchRetainsSessionStorage();
  testScanBatchUpsertPreservesExistingAddDate();
  testScanBatchReusesPreparedInsertAndTransaction();
  testSessionConstructionFailuresCloseTheConnection();
  testSessionRoundTripAndReadinessCost();
  testSelectChartMetaByPathsHydratesInInputOrder();
  testFavoriteToggleMaintainsSongReviewChartBit();
  testFavoriteFollowsMovedChartAcrossPathReuse();
  testSongReviewFavoritePersistsExactSourceBitfield();
  testSelectChartMetaByHashUsesDurableIndexedIdentity();
  testRejectedFamiliesRemainUnchanged();
  testChartQueryBehaviorMatrix();
  testDifficultyEntriesNeverCombineDifferentChartIdentities();
  testDifficultyEntryDownloadUrlsFollowTheirSourceRows();
  testExactFolderQuery();
  testFolderProbeAndCancelledReadsDoNotPoisonSession();
  testChartMigrationCompatibilityMatrix();
  testJudgeRankMetadataMigrationRequestsReparse();
  testJudgeRankMigrationPreservesAddedDatesAcrossResumedScan();
  testSolidArchiveClassificationMigration();
  testParserSemanticsMigrationIsResumable();
  testBmsonMigrationPreservesLibrary();
  testDifficultyHashMigrationPreservesLibrary();
  testSolidArchiveDirectoryLoadsOnlyArchiveRecords();
  testUnicodeSolidArchiveNameSurvivesScanAndBrowsing();
  testChartMigrationReleaseFailureDoesNotReportSuccess();
  testLegacyIosContainerPathRebasesToCurrentDocuments();
  testIosUpdateRepairsPersistedChartPaths();
  testFindBmsDownloadEntrySelectionLifecycle();
  testRemovalIsAtomicScopedAndKeepsIndependentlyRegisteredSubtrees();
  testFindBmsDownloadEntryRejectsIneligiblePaths();
  testFindBmsDownloadEntryMigratesLegacyAndNormalizesDuplicates();
  testEntryMutationsPreserveOriginalDatabasePathKey();
  testEntryUpsertPreservesOriginalDatabasePathKey();
  return 0;
}
