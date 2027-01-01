#include "support/SqliteInitializationTrace.h"
#include "support/TestFlight166Fixture.h"
#include "../src/CourseIdentity.h"
#include "../src/CourseConstraintUtils.h"
#include "../src/CoursePlaySession.h"
#include "../src/ResultPresentationUtils.h"
#include "../src/repositories/ReplayRepository.h"
#include "../src/repositories/ScoreCacheQueries.h"
#include "../src/repositories/ScoreRepository.h"
#include "../src/repositories/ScoreRepositoryInternal.h"
#include "../src/ScoreProvenance.h"
#include "../src/ScoreHistoryTime.h"
#include "../src/repositories/SqliteRAII.h"
#include "../src/targets.h"
#include "../yoga/lib/nlohmann/json.hpp"

#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if !TARGET_OS_WINDOWS
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace result_history_fixture {
struct ResultScene {
  struct Context { ScoreRepository &scoreRepository; } context;
  struct Local {
    bms_parser::ChartMeta meta;
    bool previousBestLoaded = false;
    bool courseTransitionStarted = false;
    std::optional<ResultPreviousBestData> previousBest, previousLampBest;
    struct Persistence {
      struct Attempt { result_persistence::ModernChartResult result; };
      struct Outcome { bool durable() const { return true; } };
      Attempt *chartAttempt = nullptr;
      std::optional<Outcome> chartOutcome;
    } persistenceOptions;
    bool replayResult = false;
    std::optional<ReplayData> retryData;
    std::optional<std::string> modernReplayAttemptId;
    std::optional<std::int64_t> currentScoreDateUnixSeconds;
    struct Course { std::shared_ptr<CoursePlaySession> session; } courseOptions;
  } local;
  bool courseFinal = false;
  Local *localSource() { return &local; }
  bool isCourseFinalResult() const { return courseFinal; }
  void loadPreviousBest();
  void startCourseReplay();
  std::shared_ptr<CoursePlaySession> restartedSession;
  void startCourseReplayStage(std::shared_ptr<CoursePlaySession> session) {
    restartedSession = std::move(session);
  }
};
#include "result_history_scene_methods.h"
} // namespace result_history_fixture

namespace {

class ScopedTimezone {
public:
  explicit ScopedTimezone(const char *timezone) {
    if (const auto *previous = std::getenv("TZ")) previous_ = previous;
    set(timezone);
  }

  ~ScopedTimezone() {
    set(previous_ ? previous_->c_str() : nullptr);
  }

  ScopedTimezone(const ScopedTimezone &) = delete;
  ScopedTimezone &operator=(const ScopedTimezone &) = delete;

private:
  static void set(const char *timezone) {
#if TARGET_OS_WINDOWS
    assert(_putenv_s("TZ", timezone ? timezone : "") == 0);
    _tzset();
#else
    if (timezone) {
      assert(setenv("TZ", timezone, 1) == 0);
    } else {
      assert(unsetenv("TZ") == 0);
    }
    tzset();
#endif
  }

  std::optional<std::string> previous_;
};

constexpr const char *kLegacyProvenanceJson =
    "{\"schemaVersion\":1,\"ruleset\":{\"version\":0},\"stages\":[],"
    "\"eligibility\":\"legacy-unverified\"}";
constexpr const char *kAssistedProvenanceJson =
    "{\"schemaVersion\":1,\"ruleset\":{\"version\":0},\"stages\":[],"
    "\"playback\":{\"percent\":75,\"mode\":\"pitch-shift\"},"
    "\"eligibility\":\"modified\"}";

constexpr std::string_view kShaA =
    "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
constexpr std::string_view kShaB =
    "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
constexpr std::string_view kShaC =
    "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc";
constexpr std::string_view kShaD =
    "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd";
constexpr std::string_view kMd5A = "11111111111111111111111111111111";
constexpr std::string_view kMd5B = "22222222222222222222222222222222";

void execOrAbort(sqlite3 *db, const std::string &sql) {
  char *error = nullptr;
  if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error) != SQLITE_OK) {
    std::cerr << "exec failed: " << (error != nullptr ? error : "") << "\n"
              << sql << std::endl;
    sqlite3_free(error);
    std::abort();
  }
}

bool execFailsConstraint(sqlite3 *db, const std::string &sql) {
  char *error = nullptr;
  const int result = sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &error);
  sqlite3_free(error);
  return result == SQLITE_CONSTRAINT;
}

SqliteConnectionHandle openDatabase(const std::filesystem::path &path) {
  std::filesystem::create_directories(path.parent_path());
  sqlite3 *db = nullptr;
  assert(sqlite3_open(path.string().c_str(), &db) == SQLITE_OK);
  return SqliteConnectionHandle(db);
}

int queryInt(sqlite3 *db, const std::string &sql) {
  SqliteStatementHandle stmt;
  assert(prepareSqliteStatement(db, sql, stmt) == SQLITE_OK);
  assert(sqlite3_step(stmt.get()) == SQLITE_ROW);
  return sqlite3_column_int(stmt.get(), 0);
}

std::string queryText(sqlite3 *db, const std::string &sql) {
  SqliteStatementHandle stmt;
  assert(prepareSqliteStatement(db, sql, stmt) == SQLITE_OK);
  assert(sqlite3_step(stmt.get()) == SQLITE_ROW);
  const auto *text = sqlite3_column_text(stmt.get(), 0);
  return text == nullptr ? std::string{}
                         : std::string(reinterpret_cast<const char *>(text));
}

bool tableExists(sqlite3 *db, const std::string &table) {
  SqliteStatementHandle stmt;
  assert(prepareSqliteStatement(
             db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?",
             stmt) == SQLITE_OK);
  sqlite3_bind_text(stmt.get(), 1, table.c_str(), -1, SQLITE_TRANSIENT);
  return sqlite3_step(stmt.get()) == SQLITE_ROW;
}

bool columnExists(sqlite3 *db, const std::string &table,
                  const std::string &column) {
  SqliteStatementHandle stmt;
  const std::string sql = "PRAGMA table_info(\"" + table + "\")";
  assert(prepareSqliteStatement(db, sql, stmt) == SQLITE_OK);
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    const auto *name = sqlite3_column_text(stmt.get(), 1);
    if (name != nullptr && column == reinterpret_cast<const char *>(name)) {
      return true;
    }
  }
  return false;
}

bool indexExists(sqlite3 *db, const std::string &index) {
  SqliteStatementHandle stmt;
  assert(prepareSqliteStatement(
             db, "SELECT 1 FROM sqlite_master WHERE type='index' AND name=?",
             stmt) == SQLITE_OK);
  sqlite3_bind_text(stmt.get(), 1, index.c_str(), -1, SQLITE_TRANSIENT);
  return sqlite3_step(stmt.get()) == SQLITE_ROW;
}

bool indexIsUniqueAndPartial(sqlite3 *db, const std::string &table,
                             const std::string &index) {
  SqliteStatementHandle stmt;
  const std::string sql = "PRAGMA index_list(\"" + table + "\")";
  assert(prepareSqliteStatement(db, sql, stmt) == SQLITE_OK);
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    const auto *name = sqlite3_column_text(stmt.get(), 1);
    if (name != nullptr && index == reinterpret_cast<const char *>(name)) {
      return sqlite3_column_type(stmt.get(), 2) == SQLITE_INTEGER &&
             sqlite3_column_int(stmt.get(), 2) == 1 &&
             sqlite3_column_type(stmt.get(), 4) == SQLITE_INTEGER &&
             sqlite3_column_int(stmt.get(), 4) == 1;
    }
  }
  return false;
}

std::string
legacyCourseKey(std::string_view name, std::string_view constraintJson,
                std::span<const course_identity::ChartIdentity> charts) {
  std::string key = "course:" + std::string(name) +
                    "\nconstraint:" + std::string(constraintJson) + "\n";
  for (const auto &chart : charts) {
    if (!chart.sha256.empty()) {
      key += "sha256:" + chart.sha256 + "\n";
    } else {
      key += "md5:" + chart.md5 + "\n";
    }
  }
  return key;
}

void insertCourseScoreRow(sqlite3 *db, int courseId, std::string_view courseKey,
                          std::string_view courseName,
                          std::string_view groupName,
                          std::string_view constraintJson, int totalCharts,
                          int score, int comboBreak, int clearType,
                          std::optional<int> lnMode = std::nullopt) {
  const std::string lnColumn = lnMode.has_value() ? ", ln_mode" : "";
  const std::string lnValue = lnMode.has_value() ? ", ?10" : "";
  const std::string sql =
      "INSERT INTO course_scores ("
      "course_id, course_key, course_name, course_group_name, constraint_json,"
      "gauge_type, gauge_profile, gauge_auto_shift, completed_charts,"
      "total_charts, score, max_score, max_combo, combo_break, pgreat, great,"
      "good, bad, poor, kpoor, fast, slow, final_gauge, clear_type,"
      "ruleset_version, eligibility, provenance_json" +
      lnColumn +
      ") VALUES (?1, ?2, ?3, ?4, ?5, 0, 0, 0, ?6, ?6, ?7, ?8, 0, ?9,"
      "0, 0, 0, 0, 0, 0, 0, 0, 50.0, " +
      std::to_string(clearType) + ", 0, 2, '" + kLegacyProvenanceJson + "'" +
      lnValue + ")";
  SqliteStatementHandle stmt;
  assert(prepareSqliteStatement(db, sql, stmt) == SQLITE_OK);
  sqlite3_bind_int(stmt.get(), 1, courseId);
  sqlite3_bind_text(stmt.get(), 2, courseKey.data(),
                    static_cast<int>(courseKey.size()), SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt.get(), 3, courseName.data(),
                    static_cast<int>(courseName.size()), SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt.get(), 4, groupName.data(),
                    static_cast<int>(groupName.size()), SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt.get(), 5, constraintJson.data(),
                    static_cast<int>(constraintJson.size()), SQLITE_TRANSIENT);
  sqlite3_bind_int(stmt.get(), 6, totalCharts);
  sqlite3_bind_int(stmt.get(), 7, score);
  sqlite3_bind_int(stmt.get(), 8, score * 2);
  sqlite3_bind_int(stmt.get(), 9, comboBreak);
  if (lnMode.has_value()) {
    sqlite3_bind_int(stmt.get(), 10, *lnMode);
  }
  assert(sqlite3_step(stmt.get()) == SQLITE_DONE);
}

std::string schemaSnapshot(sqlite3 *db) {
  SqliteStatementHandle stmt;
  assert(prepareSqliteStatement(
             db,
             "SELECT type || ':' || name || ':' || COALESCE(sql, '') "
             "FROM sqlite_master ORDER BY type, name",
             stmt) == SQLITE_OK);
  std::string result;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    const auto *text = sqlite3_column_text(stmt.get(), 0);
    if (text != nullptr) {
      result += reinterpret_cast<const char *>(text);
    }
    result.push_back('\n');
  }
  return result;
}

struct ScoreSchemaSnapshot {
  int userVersion = 0;
  std::string schema;
  std::string sentinel;

  bool operator==(const ScoreSchemaSnapshot &) const = default;
};

ScoreSchemaSnapshot scoreSchemaSnapshot(const std::filesystem::path &path) {
  auto db = openDatabase(path);
  return {
      .userVersion = queryInt(db.get(), "PRAGMA user_version"),
      .schema = schemaSnapshot(db.get()),
      .sentinel = queryText(db.get(), "SELECT value FROM sentinel"),
  };
}

void expectScoreSchemaRejectedWithoutMutation(
    const std::filesystem::path &path) {
  const ScoreSchemaSnapshot before = scoreSchemaSnapshot(path);
  ScoreRepository helper(path);
  assert(!helper.EnsureSchema());
  assert(scoreSchemaSnapshot(path) == before);
}

std::string readFileBytes(const std::filesystem::path &path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input),
          std::istreambuf_iterator<char>()};
}

struct PersistentDatabaseSnapshot {
  int userVersion = 0;
  std::string journalMode;
  std::string schema;
  std::string sentinel;
  std::string bytes;
  bool journalSidecar = false;
  bool walSidecar = false;
  bool shmSidecar = false;

  bool operator==(const PersistentDatabaseSnapshot &) const = default;
};

PersistentDatabaseSnapshot
persistentDatabaseSnapshot(const std::filesystem::path &path) {
  auto db = openDatabase(path);
  PersistentDatabaseSnapshot result;
  result.userVersion = queryInt(db.get(), "PRAGMA user_version");
  result.journalMode = queryText(db.get(), "PRAGMA journal_mode");
  result.schema = schemaSnapshot(db.get());
  result.sentinel = queryText(db.get(), "SELECT value FROM sentinel");
  db.reset();
  result.bytes = readFileBytes(path);
  result.journalSidecar = std::filesystem::exists(path.string() + "-journal");
  result.walSidecar = std::filesystem::exists(path.string() + "-wal");
  result.shmSidecar = std::filesystem::exists(path.string() + "-shm");
  return result;
}

void createFutureSentinelDatabase(const std::filesystem::path &path) {
  auto db = openDatabase(path);
  execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT)");
  execOrAbort(db.get(), "INSERT INTO sentinel VALUES ('unchanged')");
  execOrAbort(db.get(), "PRAGMA user_version = 99");
}

struct RawDatabaseFamilySnapshot {
  std::array<std::optional<std::string>, 4> files;

  bool operator==(const RawDatabaseFamilySnapshot &) const = default;
};

RawDatabaseFamilySnapshot
rawDatabaseFamilySnapshot(const std::filesystem::path &path) {
  constexpr std::array<const char *, 4> suffixes = {"", "-journal", "-wal",
                                                    "-shm"};
  RawDatabaseFamilySnapshot snapshot;
  for (std::size_t i = 0; i < suffixes.size(); ++i) {
    const std::filesystem::path familyPath = path.string() + suffixes[i];
    std::error_code existsError;
    const bool exists = std::filesystem::exists(familyPath, existsError);
    assert(!existsError);
    if (exists) {
      snapshot.files[i] = readFileBytes(familyPath);
    }
  }
  return snapshot;
}

bool sameDatabaseFamilyIgnoringWalSharedMemoryBytes(
    const RawDatabaseFamilySnapshot &left,
    const RawDatabaseFamilySnapshot &right) {
  return left.files[0] == right.files[0] && left.files[1] == right.files[1] &&
         left.files[2] == right.files[2] &&
         left.files[3].has_value() == right.files[3].has_value();
}

enum class FutureDatabaseState { Delete, WalAfterExit, HotJournal };

const char *futureDatabaseStateName(FutureDatabaseState state) {
  switch (state) {
  case FutureDatabaseState::Delete:
    return "delete";
  case FutureDatabaseState::WalAfterExit:
    return "wal-after-exit";
  case FutureDatabaseState::HotJournal:
    return "hot-journal";
  }
  return "unknown";
}

#if !TARGET_OS_WINDOWS
[[noreturn]] void executeChildSqlAndExit(const std::filesystem::path &path,
                                         const char *sql,
                                         bool flushCache = false) {
  sqlite3 *db = nullptr;
  if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK || db == nullptr) {
    _exit(10);
  }
  char *error = nullptr;
  if (sqlite3_exec(db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
    sqlite3_free(error);
    _exit(11);
  }
  if (flushCache && sqlite3_db_cacheflush(db) != SQLITE_OK) {
    _exit(12);
  }
  _exit(0);
}

void waitForSuccessfulChild(pid_t child) {
  int status = 0;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFEXITED(status));
  assert(WEXITSTATUS(status) == 0);
}

void createFutureDatabaseState(const std::filesystem::path &path,
                               FutureDatabaseState state) {
  std::filesystem::create_directories(path.parent_path());
  if (state == FutureDatabaseState::Delete) {
    createFutureSentinelDatabase(path);
    return;
  }
  if (state == FutureDatabaseState::HotJournal) {
    createFutureSentinelDatabase(path);
  }

  const pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    if (state == FutureDatabaseState::WalAfterExit) {
      executeChildSqlAndExit(
          path, "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
                "CREATE TABLE sentinel(value TEXT);"
                "INSERT INTO sentinel VALUES ('unchanged');"
                "PRAGMA user_version=99;");
    }
    executeChildSqlAndExit(
        path,
        "PRAGMA journal_mode=DELETE; PRAGMA synchronous=FULL;"
        "PRAGMA cache_size=1; BEGIN IMMEDIATE; PRAGMA user_version=98;"
        "CREATE TABLE uncommitted(payload BLOB);"
        "WITH RECURSIVE counter(value) AS (VALUES(1) UNION ALL "
        "SELECT value + 1 FROM counter WHERE value < 200) "
        "INSERT INTO uncommitted SELECT randomblob(4096) FROM counter;",
        true);
  }
  waitForSuccessfulChild(child);

  if (state == FutureDatabaseState::WalAfterExit) {
    assert(std::filesystem::exists(path.string() + "-wal"));
    assert(std::filesystem::exists(path.string() + "-shm"));
  } else {
    assert(std::filesystem::exists(path.string() + "-journal"));
    assert(std::filesystem::file_size(path.string() + "-journal") > 0);
  }
}

void createWalDatabaseWithVersion(const std::filesystem::path &path,
                                  int userVersion) {
  std::filesystem::create_directories(path.parent_path());
  const pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    const std::string sql =
        "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
        "CREATE TABLE sentinel(value TEXT);"
        "INSERT INTO sentinel VALUES('unchanged');"
        "PRAGMA user_version=" +
        std::to_string(userVersion);
    executeChildSqlAndExit(path, sql.c_str());
  }
  waitForSuccessfulChild(child);
  assert(std::filesystem::exists(path.string() + "-wal"));
  assert(std::filesystem::exists(path.string() + "-shm"));
}

void createLargeFutureWalDatabase(const std::filesystem::path &path) {
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(), "CREATE TABLE padding(payload BLOB)");
    execOrAbort(db.get(),
                "WITH RECURSIVE counter(value) AS (VALUES(1) UNION ALL "
                "SELECT value + 1 FROM counter WHERE value < 512) "
                "INSERT INTO padding SELECT randomblob(4096) FROM counter");
  }
  assert(std::filesystem::file_size(path) > 2 * 1024 * 1024);

  const pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    executeChildSqlAndExit(
        path, "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
              "PRAGMA user_version=99;");
  }
  waitForSuccessfulChild(child);
  assert(std::filesystem::exists(path.string() + "-wal"));
}

template <typename Operation>
void withLiveWalWriter(const std::filesystem::path &path, int userVersion,
                       const Operation &operation) {
  std::filesystem::create_directories(path.parent_path());
  int readyPipe[2] = {-1, -1};
  int releasePipe[2] = {-1, -1};
  assert(pipe(readyPipe) == 0);
  assert(pipe(releasePipe) == 0);
  const pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    close(readyPipe[0]);
    close(releasePipe[1]);
    sqlite3 *db = nullptr;
    if (sqlite3_open(path.string().c_str(), &db) != SQLITE_OK ||
        db == nullptr) {
      _exit(20);
    }
    const std::string setup =
        "PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
        "CREATE TABLE sentinel(value TEXT);"
        "INSERT INTO sentinel VALUES ('unchanged');"
        "PRAGMA user_version=" +
        std::to_string(userVersion) +
        "; BEGIN IMMEDIATE; UPDATE sentinel SET value='uncommitted';";
    char *error = nullptr;
    if (sqlite3_exec(db, setup.c_str(), nullptr, nullptr, &error) !=
        SQLITE_OK) {
      sqlite3_free(error);
      _exit(21);
    }
    const char ready = 'R';
    if (write(readyPipe[1], &ready, 1) != 1) {
      _exit(22);
    }
    char release = 0;
    if (read(releasePipe[0], &release, 1) != 1) {
      _exit(23);
    }
    _exit(0);
  }

  close(readyPipe[1]);
  close(releasePipe[0]);
  char ready = 0;
  assert(read(readyPipe[0], &ready, 1) == 1);
  assert(ready == 'R');
  close(readyPipe[0]);
  operation();
  const char release = 'X';
  assert(write(releasePipe[1], &release, 1) == 1);
  close(releasePipe[1]);
  waitForSuccessfulChild(child);
}
#endif

void createVersion4ScoreFixture(const std::filesystem::path &path,
                                bool nullableSha256 = false) {
  auto db = openDatabase(path);
  execOrAbort(
      db.get(),
      "CREATE TABLE scores ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "chart_path TEXT, chart_md5 TEXT, chart_sha256 TEXT" +
      std::string(nullableSha256 ? "," : " NOT NULL,") +
      "ln_mode INTEGER NOT NULL DEFAULT 0, chart_title TEXT,"
      "chart_artist TEXT, score INTEGER NOT NULL, max_score INTEGER NOT NULL,"
      "max_combo INTEGER NOT NULL, combo_break INTEGER NOT NULL,"
      "pgreat INTEGER NOT NULL, great INTEGER NOT NULL, good INTEGER NOT NULL,"
      "bad INTEGER NOT NULL, poor INTEGER NOT NULL, kpoor INTEGER NOT NULL,"
      "fast INTEGER NOT NULL, slow INTEGER NOT NULL, final_gauge REAL NOT NULL,"
      "clear_type INTEGER NOT NULL,"
      "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)");
  execOrAbort(
      db.get(),
      "CREATE TABLE course_scores ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT, course_id INTEGER,"
      "course_key TEXT, course_name TEXT, course_group_name TEXT,"
      "constraint_json TEXT, gauge_type INTEGER NOT NULL,"
      "gauge_profile INTEGER NOT NULL, gauge_auto_shift INTEGER NOT NULL,"
      "play_option TEXT, assist_option TEXT, completed_charts INTEGER NOT NULL,"
      "total_charts INTEGER NOT NULL, score INTEGER NOT NULL,"
      "max_score INTEGER NOT NULL, max_combo INTEGER NOT NULL,"
      "combo_break INTEGER NOT NULL, pgreat INTEGER NOT NULL,"
      "great INTEGER NOT NULL, good INTEGER NOT NULL, bad INTEGER NOT NULL,"
      "poor INTEGER NOT NULL, kpoor INTEGER NOT NULL, fast INTEGER NOT NULL,"
      "slow INTEGER NOT NULL, final_gauge REAL NOT NULL,"
      "clear_type INTEGER NOT NULL,"
      "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)");
  execOrAbort(
      db.get(),
      "INSERT INTO scores (chart_path, chart_md5, chart_sha256, ln_mode,"
      "chart_title, chart_artist, score, max_score, max_combo, combo_break,"
      "pgreat, great, good, bad, poor, kpoor, fast, slow, final_gauge,"
      "clear_type, created_at) VALUES "
      "('BMS/legacy.bms','legacy-md5','legacy-sha',2,'Legacy','Artist',"
      "1234,2000,456,7,500,100,20,3,4,5,6,7,73.5,300,"
      "'2026-01-02 03:04:05')");
  execOrAbort(
      db.get(),
      "INSERT INTO course_scores (course_id, course_key, course_name,"
      "course_group_name, constraint_json, gauge_type, gauge_profile,"
      "gauge_auto_shift, play_option, assist_option, completed_charts,"
      "total_charts, score, max_score, max_combo, combo_break, pgreat, great,"
      "good, bad, poor, kpoor, fast, slow, final_gauge, clear_type, created_at)"
      " VALUES (17,'course-key','Legacy Course','Group','{}',2,1,1,'MIRROR',"
      "'OFF',2,3,2345,6000,321,8,900,200,30,4,5,6,7,8,61.25,200,"
      "'2026-02-03 04:05:06')");
  execOrAbort(db.get(), "PRAGMA user_version = 4");
}

void createVersion5ScoreFixture(const std::filesystem::path &path) {
  createVersion4ScoreFixture(path);
  auto db = openDatabase(path);
  for (const std::string table : {"scores", "course_scores"}) {
    execOrAbort(db.get(), "ALTER TABLE " + table +
                              " ADD COLUMN ruleset_version INTEGER NOT NULL "
                              "DEFAULT 0");
    execOrAbort(db.get(), "ALTER TABLE " + table +
                              " ADD COLUMN eligibility INTEGER NOT NULL "
                              "DEFAULT 2");
    execOrAbort(db.get(), "ALTER TABLE " + table +
                              " ADD COLUMN provenance_json TEXT NOT NULL "
                              "DEFAULT '" +
                              kLegacyProvenanceJson + "'");
  }
  execOrAbort(db.get(), "PRAGMA user_version = 5");
}

void testFreshScoreInitializationSkipsHistoricalRewrites(
    const std::filesystem::path &root) {
  auto db = openDatabase(root / "fresh-score.db");
  const auto emptySchema = schemaSnapshot(db.get());
  sqlite3_commit_hook(db.get(), [](void *) { return 1; }, nullptr);
  assert(!score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  sqlite3_commit_hook(db.get(), nullptr, nullptr);
  assert(schemaSnapshot(db.get()) == emptySchema);
  assert(queryInt(db.get(), "PRAGMA user_version") == 0);
  SqliteInitializationTrace trace(db.get());
  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(queryInt(db.get(), "PRAGMA user_version") == ScoreRepository::kCurrentSchemaVersion);
  assert(score_repository_detail::CurrentSchemaIsValid(db.get()));
  assert(!trace.contains("ALTER TABLE"));
  assert(!trace.contains("DROP TABLE"));
  assert(!trace.contains("UPDATE scores"));
}

void testCurrentScoreReopenSkipsCompletedRepairs(
    const std::filesystem::path &root) {
  const auto path = root / "current-score-reopen.db";
  {
    auto db = openDatabase(path);
    assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  }
  auto db = openDatabase(path);
  SqliteInitializationTrace trace(db.get());
  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(!trace.contains("UPDATE scores SET bad_points"));
  assert(!trace.contains("UPDATE scores SET play_duration_seconds"));
}

void testExistingScoreRepairsCommitOnceAndRollbackTogether(
    const std::filesystem::path &root) {
  auto db = openDatabase(root / "existing-score-repairs.db");
  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  // Simulate a pre-marker v14 database with legacy local BP and duration data.
  execOrAbort(db.get(), "DROP TABLE score_data_repair_state");
  execOrAbort(db.get(), "DROP TRIGGER scores_play_duration_insert_guard");
  execOrAbort(db.get(), "DROP TRIGGER scores_play_duration_update_guard");
  execOrAbort(db.get(), "PRAGMA ignore_check_constraints=ON");
  execOrAbort(db.get(),
      "INSERT INTO scores(chart_sha256,score,max_score,max_combo,combo_break,"
      "pgreat,great,good,bad,poor,kpoor,fast,slow,final_gauge,clear_type,"
      "score_source,play_duration_seconds) VALUES"
      "('local',1,2,1,0,1,0,0,3,4,5,0,0,50,0,0,-7),"
      "('remote',1,2,1,0,1,0,0,3,4,5,0,0,50,0,1,12)");
  execOrAbort(db.get(), "PRAGMA ignore_check_constraints=OFF");
  const auto before = schemaSnapshot(db.get());
  sqlite3_commit_hook(db.get(), [](void *) { return 1; }, nullptr);
  assert(!score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  sqlite3_commit_hook(db.get(), nullptr, nullptr);
  assert(schemaSnapshot(db.get()) == before);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores WHERE bad_points IS NULL") == 2);
  assert(queryInt(db.get(), "SELECT play_duration_seconds FROM scores WHERE score_source=0") == -7);

  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(queryInt(db.get(), "SELECT bad_points FROM scores WHERE score_source=0") == 12);
  assert(queryInt(db.get(), "SELECT play_duration_seconds FROM scores WHERE score_source=0") == 0);
  assert(queryInt(db.get(), "SELECT bad_points IS NULL FROM scores WHERE score_source=1") == 1);
  assert(queryInt(db.get(), "SELECT play_duration_seconds FROM scores WHERE score_source=1") == 12);
  assert(queryInt(db.get(), "SELECT completed FROM score_data_repair_state") == 1);
  assert(execFailsConstraint(db.get(), "UPDATE scores SET play_duration_seconds=-1"));
  SqliteInitializationTrace trace(db.get());
  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(!trace.contains("UPDATE scores SET bad_points"));
  assert(!trace.contains("UPDATE scores SET play_duration_seconds"));
}

void testFreshScoreSchemaMatchesUpgradedColumnsAndIndexes(
    const std::filesystem::path &root) {
  const auto legacyPath = root / "schema-parity-legacy.db";
  createVersion4ScoreFixture(legacyPath);
  auto legacy = openDatabase(legacyPath);
  auto fresh = openDatabase(root / "schema-parity-fresh.db");
  assert(score_repository_detail::EnsureSchemaOnConnection(legacy.get(), {}));
  assert(score_repository_detail::EnsureSchemaOnConnection(fresh.get(), {}));
  for (const std::string table : {"scores", "course_scores"}) {
    const auto shape = "SELECT group_concat(shape,';') FROM (SELECT "
        "name||':'||type||':'||\"notnull\"||':'||COALESCE(dflt_value,'NULL')||':'||pk "
        "AS shape FROM pragma_table_info('" + table + "') ORDER BY name)";
    assert(queryText(fresh.get(), shape) == queryText(legacy.get(), shape));
    const auto indexes = "SELECT group_concat(shape,';') FROM (SELECT "
        "name||':'||\"unique\"||':'||partial AS shape FROM pragma_index_list('" +
        table + "') ORDER BY name)";
    assert(queryText(fresh.get(), indexes) == queryText(legacy.get(), indexes));
  }
}

void testNullableLegacyScoreRepairSurvivesRebuild(
    const std::filesystem::path &root) {
  const auto path = root / "nullable-sha-repair.db";
  createVersion4ScoreFixture(path, true);
  for (int reopen = 0; reopen < 2; ++reopen) {
    auto db = openDatabase(path);
    assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
    assert(queryInt(db.get(), "SELECT bad_points IS NOT NULL FROM scores") == 1);
    assert(queryInt(db.get(), "SELECT bad_points FROM scores") == 12);
    assert(queryInt(db.get(), "SELECT completed FROM score_data_repair_state") == 1);
  }
}

void testLegacyScoreUpgradeKeepsChartLookupOffCallerConnection(
    const std::filesystem::path &root) {
  for (const int version : {0, 1, -1}) {
    const auto directory = root / ("legacy-score-attach-" +
                                   std::to_string(version));
    const auto scorePath = directory / "score.db";
    const auto chartPath = directory / "chart.db";
    {
      auto charts = openDatabase(chartPath);
      execOrAbort(charts.get(),
                  "CREATE TABLE chart_meta(path TEXT, md5 TEXT, sha256 TEXT, "
                  "length INTEGER, source_priority INTEGER, "
                  "source_archive_size INTEGER, total_long_notes INTEGER, "
                  "total_backspin_notes INTEGER);");
      // Both migrations must prefer SHA-256 to MD5/path, then the smaller
      // archive at equal priority, even if another path sorts first.
      const std::string sha(kShaA);
      execOrAbort(charts.get(),
                  "INSERT INTO chart_meta VALUES "
                  "('BMS/legacy.bms','" + std::string(kMd5A) +
                      "','different',3000000,0,0,0,0),"
                      "('a.zip/chart.bms','','" + sha +
                      "',4000000,1,200,0,0),"
                      "('b.zip/chart.bms','','" + sha +
                      "',12999999,1,100,5,0)");
      if (version == 0) {
        execOrAbort(charts.get(), "UPDATE chart_meta SET sha256 = char(9) || upper(sha256)");
      }
    }
    if (version >= 0) {
      auto scores = openDatabase(scorePath);
      execOrAbort(scores.get(),
                  "CREATE TABLE scores (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                  "chart_path TEXT, chart_md5 TEXT, chart_sha256 TEXT NOT NULL,"
                  "score INTEGER NOT NULL, max_score INTEGER NOT NULL,"
                  "max_combo INTEGER NOT NULL, combo_break INTEGER NOT NULL,"
                  "pgreat INTEGER NOT NULL, great INTEGER NOT NULL,"
                  "good INTEGER NOT NULL, bad INTEGER NOT NULL,"
                  "poor INTEGER NOT NULL, kpoor INTEGER NOT NULL,"
                  "fast INTEGER NOT NULL, slow INTEGER NOT NULL,"
                  "final_gauge REAL NOT NULL, clear_type INTEGER NOT NULL,"
                  "created_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP)");
      execOrAbort(scores.get(),
                  "INSERT INTO scores VALUES (7,'BMS/legacy.bms','" +
                      std::string(kMd5A) + "','" + std::string(kShaA) +
                      "',1234,2000,456,7,500,100,20,3,4,5,6,7,73.5,300,"
                      "'2026-01-02 03:04:05')");
      if (version == 1) {
        execOrAbort(scores.get(),
                    "ALTER TABLE scores ADD COLUMN ln_mode INTEGER "
                    "NOT NULL DEFAULT 0; PRAGMA user_version = 1;"
                    "UPDATE scores SET chart_sha256 = "
                    "char(9) || upper(chart_sha256) || char(13,10)");
      }
    }
    {
      auto scores = openDatabase(scorePath);
      const auto originalSchema = schemaSnapshot(scores.get());
      for (const int attempt : {1, 2}) {
        execOrAbort(scores.get(), "BEGIN IMMEDIATE");
        if (!score_repository_detail::EnsureSchemaOnConnection(
                scores.get(), chartPath)) {
          std::cerr << "transactional legacy score upgrade failed: version="
                    << version << " attempt=" << attempt << std::endl;
          std::abort();
        }
        assert(sqlite3_get_autocommit(scores.get()) == 0);
        assert(queryInt(scores.get(), "PRAGMA user_version") ==
               ScoreRepository::kCurrentSchemaVersion);
        assert(queryInt(scores.get(),
                        "SELECT COUNT(*) FROM pragma_database_list "
                        "WHERE name='score_migration_chart'") == 0);
        execOrAbort(scores.get(), "ROLLBACK");
        assert(queryInt(scores.get(), "PRAGMA user_version") ==
               (version == 1 ? 1 : 0));
        assert(schemaSnapshot(scores.get()) == originalSchema);
        if (version >= 0) {
          assert(queryInt(scores.get(),
                          "SELECT COUNT(*) FROM scores WHERE id=7 "
                          "AND score=1234 AND final_gauge=73.5") == 1);
        }
      }
    }
    for (const bool reopening : {false, true}) {
      ScoreRepository repository(scorePath);
      repository.SetChartDatabasePath(chartPath);
      if (!repository.EnsureSchema()) {
        std::cerr << "legacy score upgrade failed: version=" << version
                  << " reopening=" << reopening << std::endl;
        std::abort();
      }
      auto scores = openDatabase(scorePath);
      assert(queryInt(scores.get(), "PRAGMA user_version") ==
             ScoreRepository::kCurrentSchemaVersion);
      assert(queryInt(scores.get(), "SELECT COUNT(*) FROM scores") ==
             (version >= 0 ? 1 : 0));
      if (version >= 0) {
        assert(queryInt(scores.get(), "SELECT ln_mode FROM scores") == 1);
        assert(queryText(scores.get(), "SELECT chart_sha256 FROM scores") == kShaA);
        assert(queryInt(scores.get(),
                        "SELECT play_duration_seconds FROM scores") == 12);
        assert(queryInt(scores.get(),
                        "SELECT COUNT(*) FROM scores WHERE id=7 AND score=1234 "
                        "AND max_score=2000 AND max_combo=456 AND combo_break=7 "
                        "AND pgreat=500 AND great=100 AND good=20 AND bad=3 "
                        "AND poor=4 AND kpoor=5 AND fast=6 AND slow=7 "
                        "AND final_gauge=73.5 AND clear_type=300 "
                        "AND created_at='2026-01-02 03:04:05'") == 1);
      }
    }
  }
}

void createVersion5CourseMigrationFixture(const std::filesystem::path &path) {
  createVersion5ScoreFixture(path);
  auto db = openDatabase(path);
  execOrAbort(db.get(), "DELETE FROM course_scores");

  const std::vector<course_identity::ChartIdentity> md5Charts = {
      {.md5 = std::string(kMd5A)}, {.md5 = std::string(kMd5B)}};
  const std::string raw = legacyCourseKey("Legacy Course", "[]", md5Charts);
  const std::string converted = course_identity::makeCourseKey(md5Charts, "[]");
  const std::string canonical = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaC), .md5 = std::string(kMd5A)}},
      "[]");

  insertCourseScoreRow(db.get(), 17, raw, "Legacy Course", "Legacy Group", "[]",
                       2, 2345, 8, kClearTypeHardClearRank);
  insertCourseScoreRow(db.get(), 18, canonical, "Canonical", "Group", "[]", 1,
                       1234, 4, kClearTypeEasyClearRank);
  insertCourseScoreRow(db.get(), 19, "not-a-course-key", "Malformed", "Group",
                       "[]", 1, 1000, 5, kClearTypeNormalClearRank);
  insertCourseScoreRow(db.get(), 20, "", "Blank", "Group", "[]", 1, 900, 6,
                       kClearTypeAssistedEasyClearRank);
  assert(!converted.empty());
}

void createVersion6StaleScoreSummaryFixture(const std::filesystem::path &path) {
  createVersion5ScoreFixture(path);
  auto db = openDatabase(path);
  execOrAbort(db.get(), "DELETE FROM scores");
  execOrAbort(
      db.get(),
      "ALTER TABLE course_scores ADD COLUMN legacy_course_key TEXT NOT NULL "
      "DEFAULT ''");
  execOrAbort(db.get(),
              "ALTER TABLE course_scores ADD COLUMN ln_mode INTEGER NOT NULL "
              "DEFAULT -1");
  execOrAbort(db.get(),
              "CREATE INDEX idx_course_scores_key_ln_mode_clear_type ON "
              "course_scores(course_key, ln_mode, clear_type)");
  const char *scoreIndexes[] = {
      "CREATE INDEX idx_scores_chart_sha256 ON scores(chart_sha256)",
      "CREATE INDEX idx_scores_chart_md5 ON scores(chart_md5)",
      "CREATE INDEX idx_scores_chart_path ON scores(chart_path)",
      "CREATE INDEX idx_scores_chart_sha256_clear_type ON "
      "scores(chart_sha256, clear_type)",
      "CREATE INDEX idx_scores_chart_md5_clear_type ON "
      "scores(chart_md5, clear_type)",
      "CREATE INDEX idx_scores_chart_path_clear_type ON "
      "scores(chart_path, clear_type)",
      "CREATE INDEX idx_scores_chart_sha256_ln_mode ON "
      "scores(chart_sha256, ln_mode)",
      "CREATE INDEX idx_scores_chart_md5_ln_mode ON "
      "scores(chart_md5, ln_mode)",
      "CREATE INDEX idx_scores_chart_path_ln_mode ON "
      "scores(chart_path, ln_mode)",
      "CREATE INDEX idx_scores_identity_ln_mode ON "
      "scores(chart_sha256, chart_md5, chart_path, ln_mode)",
      "CREATE INDEX idx_scores_created_at ON scores(created_at)",
      "CREATE INDEX idx_course_scores_course_id ON course_scores(course_id)",
      "CREATE INDEX idx_course_scores_course_id_clear_type ON "
      "course_scores(course_id, clear_type)",
      "CREATE INDEX idx_course_scores_course_key ON course_scores(course_key)",
      "CREATE INDEX idx_course_scores_clear_type ON course_scores(clear_type)",
      "CREATE INDEX idx_course_scores_created_at ON course_scores(created_at)",
  };
  for (const char *indexSql : scoreIndexes) {
    execOrAbort(db.get(), indexSql);
  }

  const std::string insertScores =
      "INSERT INTO scores (chart_path, chart_md5, chart_sha256, ln_mode, "
      "chart_title, chart_artist, score, max_score, max_combo, combo_break, "
      "pgreat, great, good, bad, poor, kpoor, fast, slow, final_gauge, "
      "clear_type, ruleset_version, eligibility, provenance_json, created_at) "
      "VALUES "
      "('assisted.bms','assisted-md5','" +
      std::string(kShaA) +
      "',2,'Assisted','Artist',180,200,100,0,90,0,0,0,0,0,0,0,100," +
      std::to_string(kClearTypeHardClearRank) + ",0,1,'" +
      kAssistedProvenanceJson +
      "','2026-03-01 00:00:00'),"
      "('neutral.bms','neutral-md5','" +
      std::string(kShaB) +
      "',2,'Neutral','Artist',190,200,100,0,95,0,0,0,0,0,0,0,100," +
      std::to_string(kClearTypeFullComboRank) + ",0,2,'" +
      kLegacyProvenanceJson + "','2026-03-02 00:00:00')";
  execOrAbort(db.get(), insertScores);

  const auto summaryError =
      score_cache_queries::ensureScoreSummarySchema(db.get());
  assert(!summaryError.has_value());
  // Schema setup now rebuilds summaries. Replace them with the stale v6
  // contents this migration fixture deliberately exercises.
  execOrAbort(db.get(), "DELETE FROM score_sha256_clear_rank_cache");
  execOrAbort(db.get(), "DELETE FROM score_sha256_best_score_cache");
  execOrAbort(
      db.get(),
      "INSERT INTO score_sha256_clear_rank_cache(chart_sha256, ln_mode, rank) "
      "SELECT lower(chart_sha256), ln_mode, " +
          std::to_string(kClearTypeFullComboRank) + " FROM scores");
  execOrAbort(
      db.get(),
      "INSERT INTO score_sha256_best_score_cache(chart_sha256, ln_mode, "
      "score_id, score, max_score, max_combo, combo_break, final_gauge, "
      "clear_type, clear_rank, score_rank, created_at) SELECT "
      "lower(chart_sha256), ln_mode, id, score, max_score, max_combo, "
      "combo_break, final_gauge, clear_type, " +
          std::to_string(kClearTypeFullComboRank) +
          ", 'AA', created_at FROM scores");
  execOrAbort(db.get(), "PRAGMA user_version = 6");
}

std::string chartOutcome(sqlite3 *db) {
  return queryText(
      db,
      "SELECT score || '|' || max_score || '|' || max_combo || '|' || "
      "combo_break || '|' || pgreat || '|' || great || '|' || good || '|' || "
      "bad || '|' || poor || '|' || kpoor || '|' || fast || '|' || slow || "
      "'|' || final_gauge || '|' || clear_type || '|' || created_at "
      "FROM scores WHERE id=1");
}

std::string courseOutcome(sqlite3 *db) {
  return queryText(
      db,
      "SELECT completed_charts || '|' || total_charts || '|' || score || '|' "
      "|| max_score || '|' || max_combo || '|' || combo_break || '|' || "
      "pgreat || '|' || great || '|' || good || '|' || bad || '|' || poor || "
      "'|' || kpoor || '|' || fast || '|' || slow || '|' || final_gauge || "
      "'|' || clear_type || '|' || created_at FROM course_scores WHERE id=1");
}

ScoreProvenance sampleProvenance(const std::string &hash) {
  ScoreProvenanceBuildInput input;
  input.chartMeta.MD5 = "md5-" + hash;
  input.chartMeta.SHA256 = "sha-" + hash;
  input.chartMeta.Rank = 2;
  input.chartMeta.TotalNotes = 100;
  input.longNoteMode = 2;
  input.judgeRankSource = JudgeRankSource::Chart;
  input.sourceJudgeRank = 2;
  input.effectiveJudgeWindows = {
      {PGreat, {-10'000, 10'000}}, {Great, {-30'000, 30'000}},
      {Good, {-75'000, 75'000}},   {Bad, {-200'000, 200'000}},
      {Kpoor, {-1'000'000, 0}},
  };
  input.totalNotes = 100;
  input.effectiveGaugeTotal = 176.0;
  input.candidateSelection = gameplay::CandidateSelectionMode::LR2;
  input.ruleset = RulesetDescriptor::Current();
  ScoreProvenance value = makeScoreProvenance(input);
  value.gaugeType = GaugeType::Hard;
  value.player1 = {.option = "RANDOM", .seed = 1234};
  value.inputDevices = {InputDeviceCategory::Keyboard};
  value.eligibility = ScoreEligibility::Verified;
  return value;
}

bms_parser::ChartMeta sampleMeta(const std::filesystem::path &root,
                                 const std::string &hash) {
  bms_parser::ChartMeta meta;
  meta.BmsPath = root / "BMS" / (hash + ".bms");
  meta.MD5 = std::string(kMd5A);
  meta.SHA256 = std::string(kShaA);
  meta.Title = "Title " + hash;
  meta.Artist = "Artist";
  meta.TotalNotes = 100;
  meta.TotalLongNotes = 2;
  meta.LnMode = 2;
  return meta;
}

RhythmState sampleState(int pgreat, int great) {
  RhythmState state(nullptr, false);
  state.judgeCount[PGreat] = pgreat;
  state.judgeCount[Great] = great;
  state.maxCombo = pgreat + great;
  state.comboBreak = 1;
  state.fastCount = 3;
  state.slowCount = 4;
  state.currentGauge = 82.5f;
  return state;
}

std::string scoreAttemptId(int suffix) {
  assert(suffix >= 0 && suffix <= 4095);
  std::string value = "00000000-0000-4000-8000-000000000000";
  constexpr std::string_view digits = "0123456789abcdef";
  value[value.size() - 3] =
      digits[static_cast<std::size_t>((suffix / 256) % 16)];
  value[value.size() - 2] =
      digits[static_cast<std::size_t>((suffix / 16) % 16)];
  value.back() = digits[static_cast<std::size_t>(suffix % 16)];
  return value;
}

result_persistence::PendingChartScoreWrite
samplePendingScore(const std::filesystem::path &root, const std::string &name,
                   int suffix, std::string createdAt, int pgreat = 20,
                   int great = 5) {
  const bms_parser::ChartMeta meta = sampleMeta(root, name);
  const RhythmState state = sampleState(pgreat, great);
  const ScoreProvenance provenance = sampleProvenance(name);
  return {
      .attemptId = scoreAttemptId(suffix),
      .replayId = suffix + 1,
      .createdAt = std::move(createdAt),
      .score = result_persistence::captureChartScoreWrite(
          meta, state, provenance, scoreLongNoteModeForClearLamp(meta)),
  };
}

void removeAttemptIdentityFromCurrentSchema(sqlite3 *db) {
  if (indexExists(db, "idx_scores_attempt_id")) {
    execOrAbort(db, "DROP INDEX idx_scores_attempt_id");
  }
  if (columnExists(db, "scores", "attempt_id")) {
    execOrAbort(db, "ALTER TABLE scores DROP COLUMN attempt_id");
  }
}

void removeImportedIrFromCurrentSchema(sqlite3 *db) {
  if (indexExists(db, "idx_scores_imported_ir_identity")) {
    execOrAbort(db, "DROP INDEX idx_scores_imported_ir_identity");
  }
  execOrAbort(db,
              "DROP TRIGGER IF EXISTS score_sha256_summary_after_insert;"
              "DROP TABLE IF EXISTS goal_gauge_best");
  for (const std::string column : {"source_sync_generation",
                                   "source_remote_score_id",
                                   "source_server_origin",
                                   "source_provider_id", "score_source"}) {
    if (columnExists(db, "scores", column)) {
      execOrAbort(db, "ALTER TABLE scores DROP COLUMN " + column);
    }
  }
}

void createVersion8ScoreFixture(const std::filesystem::path &path) {
  createVersion4ScoreFixture(path);
  {
    ScoreRepository bootstrap(path);
    assert(bootstrap.EnsureSchema());
  }
  auto db = openDatabase(path);
  removeImportedIrFromCurrentSchema(db.get());
  removeAttemptIdentityFromCurrentSchema(db.get());
  execOrAbort(db.get(), "PRAGMA user_version = 8");
  assert(!columnExists(db.get(), "scores", "attempt_id"));
  assert(!indexExists(db.get(), "idx_scores_attempt_id"));
}

ScoreProvenance readStoredProvenance(sqlite3 *db, const std::string &table,
                                     int id) {
  const std::string json =
      queryText(db, "SELECT provenance_json FROM " + table +
                        " WHERE id=" + std::to_string(id));
  std::string error;
  const auto value = deserializeScoreProvenance(json, error);
  assert(value.has_value());
  assert(error.empty());
  return *value;
}

// A migration that reaches the current version needs a completed scan.
// Do not depend on the developer's installed library or its rebuild state.
std::filesystem::path scannedEmptyLibrary(const std::filesystem::path &root) {
  const auto chartPath = root / "scanned-empty-chart.db";
  if (!std::filesystem::exists(chartPath)) {
    auto charts = openDatabase(chartPath);
    execOrAbort(charts.get(),
        "CREATE TABLE chart_meta(path TEXT, md5 TEXT, sha256 TEXT, length INTEGER, "
        "source_priority INTEGER, source_archive_size INTEGER);"
        "CREATE TABLE chart_meta_rebuild_state(required INTEGER);"
        "INSERT INTO chart_meta_rebuild_state VALUES(0)");
  }
  return chartPath;
}

void testVersion8MigrationAddsCurrentScoreIdentity(
    const std::filesystem::path &root) {
  const auto path = root / "migration-v9-attempt-identity" / "score.db";
  createVersion8ScoreFixture(path);
  ScoreRepository helper(path);
  helper.SetChartDatabasePath(scannedEmptyLibrary(root));
  assert(helper.EnsureSchema());

  auto db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(columnExists(db.get(), "scores", "attempt_id"));
  assert(indexExists(db.get(), "idx_scores_attempt_id"));
  assert(indexIsUniqueAndPartial(db.get(), "scores", "idx_scores_attempt_id"));
  assert(queryText(db.get(),
                   "SELECT sql FROM sqlite_master WHERE type='index' AND "
                   "name='idx_scores_attempt_id'")
             .find("WHERE attempt_id IS NOT NULL") != std::string::npos);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(db.get(),
                  "SELECT COUNT(*) FROM scores WHERE attempt_id IS NULL") == 1);
  assert(columnExists(db.get(), "scores", "score_source"));
  assert(indexExists(db.get(), "idx_scores_imported_ir_identity"));
  const std::string migratedSchema = schemaSnapshot(db.get());
  db.reset();

  assert(helper.EnsureSchema());
  db = openDatabase(path);
  assert(schemaSnapshot(db.get()) == migratedSchema);
}

void testStaleVersionRecognizesAppliedAttemptIdentity(
    const std::filesystem::path &root) {
  const auto path = root / "stale-v8-applied-attempt-identity" / "score.db";
  {
    ScoreRepository bootstrap(path);
    assert(bootstrap.EnsureSchema());
  }

  auto db = openDatabase(path);
  const std::string currentSchema = schemaSnapshot(db.get());
  assert(columnExists(db.get(), "scores", "attempt_id"));
  assert(indexExists(db.get(), "idx_scores_attempt_id"));
  execOrAbort(db.get(), "PRAGMA user_version = 8");
  db.reset();

  ScoreRepository helper(path);
  helper.SetChartDatabasePath(scannedEmptyLibrary(root));
  assert(helper.EnsureSchema());
  db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(schemaSnapshot(db.get()) == currentSchema);
}

void testStaleVersionRejectsPartialAttemptIdentity(
    const std::filesystem::path &root) {
  const auto path = root / "stale-v8-partial-attempt-identity" / "score.db";
  {
    ScoreRepository bootstrap(path);
    assert(bootstrap.EnsureSchema());
  }

  auto db = openDatabase(path);
  execOrAbort(db.get(), "DROP INDEX idx_scores_attempt_id");
  execOrAbort(db.get(), "PRAGMA user_version = 8");
  const std::string partialSchema = schemaSnapshot(db.get());
  db.reset();

  ScoreRepository helper(path);
  assert(!helper.EnsureSchema());
  db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") == 8);
  assert(columnExists(db.get(), "scores", "attempt_id"));
  assert(!indexExists(db.get(), "idx_scores_attempt_id"));
  assert(schemaSnapshot(db.get()) == partialSchema);
}

void testCurrentVersionRejectsMissingAttemptIdentityIndexWithoutMutation(
    const std::filesystem::path &root) {
  const auto path = root / "current-v10-missing-attempt-index" / "score.db";
  {
    ScoreRepository bootstrap(path);
    assert(bootstrap.EnsureSchema());
  }

  auto db = openDatabase(path);
  execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT NOT NULL)");
  execOrAbort(db.get(), "INSERT INTO sentinel VALUES ('rollback-base-repair')");
  execOrAbort(db.get(), "DROP INDEX idx_scores_attempt_id");
  execOrAbort(db.get(), "DROP INDEX idx_scores_chart_sha256");
  db.reset();

  expectScoreSchemaRejectedWithoutMutation(path);
  db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(!indexExists(db.get(), "idx_scores_attempt_id"));
  assert(!indexExists(db.get(), "idx_scores_chart_sha256"));
}

void testCurrentVersionRejectsMalformedAttemptIdentityIndexes(
    const std::filesystem::path &root) {
  const auto assertMalformedIndexRejected =
      [&](const std::string &name, const std::string &replacementSql) {
        const auto path = root / name / "score.db";
        {
          ScoreRepository bootstrap(path);
          assert(bootstrap.EnsureSchema());
        }
        auto db = openDatabase(path);
        execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT NOT NULL)");
        execOrAbort(db.get(), "INSERT INTO sentinel VALUES ('" + name + "')");
        execOrAbort(db.get(), "DROP INDEX idx_scores_attempt_id");
        execOrAbort(db.get(), replacementSql);
        db.reset();
        expectScoreSchemaRejectedWithoutMutation(path);
      };

  assertMalformedIndexRejected(
      "current-v10-nonunique-attempt-index",
      "CREATE INDEX idx_scores_attempt_id ON scores(attempt_id) WHERE "
      "attempt_id IS NOT NULL");
  assertMalformedIndexRejected(
      "current-v10-wrong-predicate-attempt-index",
      "CREATE UNIQUE INDEX idx_scores_attempt_id ON scores(attempt_id) WHERE "
      "attempt_id IS NULL");
}

void testCachedHelperRevalidatesAttemptIdentitySchema(
    const std::filesystem::path &root) {
  const auto path =
      root / "cached-current-v10-missing-attempt-index" / "score.db";
  ScoreRepository helper(path);
  const auto pending =
      samplePendingScore(root, "cached-current-v10-missing-attempt-index", 12,
                         "2026-07-14 08:09:10");
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::Inserted);

  auto db = openDatabase(path);
  execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT NOT NULL)");
  execOrAbort(db.get(), "INSERT INTO sentinel VALUES ('cached-validation')");
  execOrAbort(db.get(), "DROP INDEX idx_scores_attempt_id");
  db.reset();
  const ScoreSchemaSnapshot before = scoreSchemaSnapshot(path);

  assert(!helper.EnsureSchema());
  std::string bindError;
  assert(!helper.BindDatabasePath(path, bindError));
  assert(!bindError.empty());
  const auto retry = helper.SaveProjectedScore(pending);
  assert(retry.status == result_persistence::ProjectionStatus::StorageFailure);
  assert(scoreSchemaSnapshot(path) == before);
  db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
}

void testFutureVersionRejectsBeforeAttemptIdentityInspection(
    const std::filesystem::path &root) {
  const auto path = root / "future-score-before-attempt-inspection" / "score.db";
  {
    ScoreRepository bootstrap(path);
    assert(bootstrap.EnsureSchema());
  }
  auto db = openDatabase(path);
  execOrAbort(db.get(), "DROP INDEX idx_scores_attempt_id");
  execOrAbort(db.get(), "PRAGMA user_version = " +
                            std::to_string(
                                ScoreRepository::kCurrentSchemaVersion + 1));
  db.reset();
  const auto before = rawDatabaseFamilySnapshot(path);
  ScoreRepository helper(path);
  assert(!helper.EnsureSchema());
  assert(rawDatabaseFamilySnapshot(path) == before);
  db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion + 1);
  assert(!indexExists(db.get(), "idx_scores_attempt_id"));
}

void testLegacyNullAttemptScoresRemainRepeatable(
    const std::filesystem::path &root) {
  const auto path = root / "legacy-null-score-attempt" / "score.db";
  ScoreRepository helper(path);
  const auto meta = sampleMeta(root, "legacy-null-score-attempt");
  const auto state = sampleState(12, 3);
  const auto provenance = sampleProvenance("legacy-null-score-attempt");

  assert(helper.SaveScore(meta, state, provenance));
  assert(helper.SaveScore(meta, state, provenance));

  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 2);
  assert(queryInt(db.get(),
                  "SELECT COUNT(*) FROM scores WHERE attempt_id IS NULL") == 2);
}

void testProjectedScoreIsIdempotent(const std::filesystem::path &root) {
  const auto path = root / "projected-score-idempotent" / "score.db";
  ScoreRepository helper(path);
  const auto pending = samplePendingScore(root, "projected-score-idempotent", 1,
                                          "2026-07-14 01:02:03");
  const std::uint64_t revisionBefore = helper.GetRevision();

  auto md5OnlyIdentity = pending;
  md5OnlyIdentity.score.chartSha256.clear();
  const auto rejected = helper.SaveProjectedScore(md5OnlyIdentity);
  assert(rejected.status ==
         result_persistence::ProjectionStatus::IntegrityConflict);
  assert(!rejected.diagnostic.empty());
  assert(helper.GetRevision() == revisionBefore);

  const auto first = helper.SaveProjectedScore(pending);
  const std::uint64_t revisionAfterInsert = helper.GetRevision();
  const auto second = helper.SaveProjectedScore(pending);

  assert(first.status == result_persistence::ProjectionStatus::Inserted);
  assert(first.diagnostic.empty());
  assert(second.status == result_persistence::ProjectionStatus::AlreadyPresent);
  assert(second.diagnostic.empty());
  assert(revisionAfterInsert == revisionBefore + 1);
  assert(helper.GetRevision() == revisionAfterInsert);
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryText(db.get(), "SELECT attempt_id FROM scores") ==
         pending.attemptId);
}

void testProjectedScoreConflictDoesNotMutateExistingRow(
    const std::filesystem::path &root) {
  const auto path = root / "projected-score-conflict" / "score.db";
  ScoreRepository helper(path);
  const auto pending = samplePendingScore(root, "projected-score-conflict", 2,
                                          "2026-07-14 02:03:04");
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::Inserted);
  const std::uint64_t revisionAfterInsert = helper.GetRevision();

  auto judgementConflict = pending;
  ++judgementConflict.score.pGreat;
  const auto conflict = helper.SaveProjectedScore(judgementConflict);
  assert(conflict.status ==
         result_persistence::ProjectionStatus::IntegrityConflict);
  assert(!conflict.diagnostic.empty());

  auto timestampConflict = pending;
  timestampConflict.createdAt += ".001";
  assert(helper.SaveProjectedScore(timestampConflict).status ==
         result_persistence::ProjectionStatus::IntegrityConflict);

  auto textConflict = pending;
  textConflict.score.chartTitle += " changed";
  assert(helper.SaveProjectedScore(textConflict).status ==
         result_persistence::ProjectionStatus::IntegrityConflict);

  auto floatConflict = pending;
  floatConflict.score.finalGauge =
      std::nextafter(floatConflict.score.finalGauge, 100.0f);
  assert(helper.SaveProjectedScore(floatConflict).status ==
         result_persistence::ProjectionStatus::IntegrityConflict);

  auto provenanceConflict = pending;
  provenanceConflict.score.provenance.player1.seed = 4321;
  assert(helper.SaveProjectedScore(provenanceConflict).status ==
         result_persistence::ProjectionStatus::IntegrityConflict);

  assert(helper.GetRevision() == revisionAfterInsert);
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(db.get(), "SELECT pgreat FROM scores") ==
         pending.score.pGreat);
  assert(queryText(db.get(), "SELECT chart_title FROM scores") ==
         pending.score.chartTitle);
  assert(queryText(db.get(), "SELECT created_at FROM scores") ==
         pending.createdAt);
  assert(readStoredProvenance(db.get(), "scores", 1) ==
         pending.score.provenance);
}

void testProjectedScoreUsesReplayTimestamp(const std::filesystem::path &root) {
  const auto path = root / "projected-score-timestamp" / "score.db";
  ScoreRepository helper(path);
  const auto pending = samplePendingScore(root, "projected-score-timestamp", 3,
                                          "2024-02-29 23:59:58.987654");
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::Inserted);

  auto db = openDatabase(path);
  assert(queryText(db.get(), "SELECT created_at FROM scores") ==
         pending.createdAt);
  db.reset();
  const auto best =
      helper.LoadBestScore(sampleMeta(root, "projected-score-timestamp"));
  assert(best.has_value());
  assert(best->createdAt == pending.createdAt);
  assert(best->attemptId == pending.attemptId);
}

void testRecentScoreImprovementsMatchScoreLogDayFolders(
    const std::filesystem::path &root) {
  ScopedTimezone timezone("UTC0");
  const auto path = root / "recent-score-improvements" / "score.db";
  ScoreRepository helper(path);
  auto save = [&](std::string_view chart, char hashDigit, int suffix,
                  std::string timestamp, int score, int clearType,
                  int longNoteMode = long_note_mode::kLnValue) {
    auto pending = samplePendingScore(root, std::string(chart), suffix,
                                      std::move(timestamp));
    pending.score.chartSha256.assign(64, hashDigit);
    pending.score.score = score;
    pending.score.clearType = clearType;
    pending.score.longNoteMode = longNoteMode;
    assert(helper.SaveProjectedScore(pending).status ==
           result_persistence::ProjectionStatus::Inserted);
  };
  save("update-a", 'c', 310, "2026-07-13 23:00:00", 100,
       kClearTypeFailedRank);
  save("update-a", 'c', 311, "2026-07-14 01:00:00", 150,
       kClearTypeFailedRank);
  save("update-a", 'c', 312, "2026-07-14 02:00:00", 140,
       kClearTypeNormalClearRank);
  save("update-a", 'c', 313, "2026-07-15 03:00:00", 140,
       kClearTypeNormalClearRank);
  save("update-b", 'd', 314, "2026-07-15 04:00:00", 20,
       kClearTypeEasyClearRank);
  save("update-cn", 'e', 315, "2026-07-15 05:00:00", 40,
       kClearTypeNormalClearRank, long_note_mode::kCnValue);
  save("update-any", 'f', 316, "2026-07-15 06:00:00", 50,
       kClearTypeHardClearRank, -1);

  auto db = openDatabase(path);
  const auto now = static_cast<std::int64_t>(queryInt(
      db.get(), "SELECT CAST(strftime('%s', '2026-07-15 12:00:00') AS INTEGER)"));
  db.reset();
  const auto updates = helper.LoadRecentScoreImprovements(
      now, long_note_mode::kLnValue);
  const std::string updateAHash(64, 'c');
  const std::string updateBHash(64, 'd');
  assert(updates.score[1].contains(updateAHash));
  assert(!updates.score[0].contains(updateAHash));
  assert(updates.lamp[1].contains(updateAHash));
  assert(!updates.lamp[0].contains(updateAHash));
  assert(updates.score[0].contains(updateBHash) &&
         updates.lamp[0].contains(updateBHash));
  assert(!updates.score[0].contains(std::string(64, 'e')) &&
         !updates.lamp[0].contains(std::string(64, 'e')));
  assert(updates.score[0].contains(std::string(64, 'f')) &&
         updates.lamp[0].contains(std::string(64, 'f')));
}

void testRecentScoreImprovementsCompareApplicableLongNoteModes(
    const std::filesystem::path &root) {
  ScopedTimezone timezone("UTC0");
  struct ModeFixture {
    const char *name;
    int previousMode;
    int currentMode;
    int currentScore;
    int currentClear;
    bool scoreImproved;
    bool lampImproved;
  };
  bool allMatched = true;
  for (const int selectedMode : long_note_mode::kPlayableValues) {
    const int otherMode = selectedMode == long_note_mode::kLnValue
                              ? long_note_mode::kCnValue
                              : long_note_mode::kLnValue;
    const std::array fixtures{
        ModeFixture{"legacy-worse-exact", 0, selectedMode, 100,
                    kClearTypeEasyClearRank, false, false},
        ModeFixture{"legacy-equal-exact", 0, selectedMode, 150,
                    kClearTypeNormalClearRank, false, false},
        ModeFixture{"legacy-better-exact", 0, selectedMode, 160,
                    kClearTypeHardClearRank, true, true},
        ModeFixture{"legacy-score-only", 0, selectedMode, 160,
                    kClearTypeEasyClearRank, true, false},
        ModeFixture{"legacy-lamp-only", 0, selectedMode, 100,
                    kClearTypeHardClearRank, false, true},
        ModeFixture{"other-mode-baseline-excluded", otherMode, selectedMode,
                    100, kClearTypeEasyClearRank, true, true},
        ModeFixture{"other-mode-attempt-excluded", 0, otherMode, 160,
                    kClearTypeHardClearRank, false, false},
        ModeFixture{"shared-worse-exact", -1, selectedMode, 100,
                    kClearTypeEasyClearRank, false, false},
        ModeFixture{"shared-better-exact", -1, selectedMode, 160,
                    kClearTypeHardClearRank, true, true},
        ModeFixture{"exact-worse-shared", selectedMode, -1, 100,
                    kClearTypeEasyClearRank, false, false},
        ModeFixture{"exact-better-shared", selectedMode, -1, 160,
                    kClearTypeHardClearRank, true, true},
        ModeFixture{"legacy-worse-shared", 0, -1, 100,
                    kClearTypeEasyClearRank, false, false},
        ModeFixture{"shared-worse-legacy", -1, 0, 100,
                    kClearTypeEasyClearRank, false, false},
        ModeFixture{"exact-worse-legacy", selectedMode, 0, 100,
                    kClearTypeEasyClearRank, false, false},
        ModeFixture{"shared-score-only", -1, -1, 160,
                    kClearTypeEasyClearRank, true, false},
        ModeFixture{"shared-lamp-only", -1, -1, 100,
                    kClearTypeHardClearRank, false, true}};
    for (const auto &fixture : fixtures) {
      const auto path = root / "recent-score-mode-comparison" /
                        std::to_string(selectedMode) / fixture.name / "score.db";
      ScoreRepository helper(path);
      assert(helper.EnsureSchema());
      auto database = openDatabase(path);
      const auto insert = [&](int mode, int score, int clearType,
                              const char *timestamp) {
        execOrAbort(database.get(),
            "INSERT INTO scores (chart_sha256, ln_mode, score, max_score, "
            "max_combo, combo_break, pgreat, great, good, bad, poor, kpoor, "
            "fast, slow, final_gauge, clear_type, eligibility, provenance_json, "
            "score_source, created_at) VALUES ('" + std::string(kShaA) +
            "', " + std::to_string(mode) + ", " + std::to_string(score) +
            ", 200, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 75.0, " +
            std::to_string(clearType) + ", 2, '" +
            kLegacyProvenanceJson + "', 0, '" + timestamp + "')");
      };
      insert(fixture.previousMode, 150, kClearTypeNormalClearRank,
             "2026-06-01 12:00:00");
      insert(fixture.currentMode, fixture.currentScore, fixture.currentClear,
             "2026-07-15 01:00:00");
      const auto now = queryInt(database.get(),
          "SELECT unixepoch('2026-07-15 12:00:00')");
      database.reset();
      const auto updates = helper.LoadRecentScoreImprovements(now, selectedMode);
      for (std::size_t day = 0; day < updates.score.size(); ++day) {
        const bool expectedScore = day == 0 && fixture.scoreImproved;
        const bool expectedLamp = day == 0 && fixture.lampImproved;
        if (updates.score[day].contains(std::string(kShaA)) != expectedScore ||
            updates.lamp[day].contains(std::string(kShaA)) != expectedLamp) {
          std::cerr << "Mode fixture " << fixture.name << ", selected mode "
                    << selectedMode << ", day " << day << std::endl;
          allMatched = false;
        }
      }
    }
  }
  assert(allMatched);
}

void testRecentScoreImprovementsUseLocalCalendarDays(
    const std::filesystem::path &root) {
  struct CalendarFixture {
    const char *name;
    const char *timezone;
    const char *now;
    std::array<const char *, 4> boundaries;
  };
  const std::array fixtures{
      CalendarFixture{"utc", "UTC0", "2026-01-01 12:00:00",
                      {"2026-01-02 00:00:00", "2026-01-01 00:00:00",
                       "2025-12-31 00:00:00", "2025-12-03 00:00:00"}},
      CalendarFixture{"east", "JST-9", "2025-12-31 16:00:00",
                      {"2026-01-01 15:00:00", "2025-12-31 15:00:00",
                       "2025-12-30 15:00:00", "2025-12-02 15:00:00"}},
      CalendarFixture{"west", "EST5EDT", "2026-01-02 02:00:00",
                      {"2026-01-02 05:00:00", "2026-01-01 05:00:00",
                       "2025-12-31 05:00:00", "2025-12-03 05:00:00"}},
      CalendarFixture{"spring", "EST5EDT", "2026-03-09 16:00:00",
                      {"2026-03-10 04:00:00", "2026-03-09 04:00:00",
                       "2026-03-08 05:00:00", "2026-02-08 05:00:00"}},
      CalendarFixture{"fall", "EST5EDT", "2026-11-02 17:00:00",
                      {"2026-11-03 05:00:00", "2026-11-02 05:00:00",
                       "2026-11-01 04:00:00", "2026-10-04 04:00:00"}}};
  bool allMatched = true;
  for (const auto &fixture : fixtures) {
    ScopedTimezone timezone(fixture.timezone);
    const auto path = root / (std::string("calendar-") + fixture.name) / "score.db";
    ScoreRepository helper(path);
    assert(helper.EnsureSchema());
    auto database = openDatabase(path);
    const auto now = queryInt(database.get(),
        "SELECT unixepoch('" + std::string(fixture.now) + "')");
    constexpr std::array expectedDays{0, -1, 1, 0, 2, 1, -1, 29};
    for (std::size_t sample = 0; sample < expectedDays.size(); ++sample) {
      const auto timestamp = queryText(database.get(),
          "SELECT datetime('" + std::string(fixture.boundaries[sample / 2]) +
          "', '" + (sample % 2 == 0 ? "-1 second" : "+0 seconds") + "')");
      auto pending = samplePendingScore(root,
          std::string(fixture.name) + std::to_string(sample), 400 + sample,
          timestamp);
      pending.score.chartSha256.assign(64, "0123456789abcdef"[sample]);
      pending.score.longNoteMode = long_note_mode::kLnValue;
      pending.score.score = 100;
      pending.score.clearType = kClearTypeNormalClearRank;
      assert(helper.SaveProjectedScore(pending).status ==
             result_persistence::ProjectionStatus::Inserted);
    }
    database.reset();
    const auto updates = helper.LoadRecentScoreImprovements(
        now, long_note_mode::kLnValue);
    for (std::size_t sample = 0; sample < expectedDays.size(); ++sample) {
      const std::string hash(64, "0123456789abcdef"[sample]);
      for (std::size_t day = 0; day < updates.score.size(); ++day) {
        const bool expected = static_cast<int>(day) == expectedDays[sample];
        if (updates.score[day].contains(hash) != expected ||
            updates.lamp[day].contains(hash) != expected) {
          std::cerr << "Calendar fixture " << fixture.name << ", sample "
                    << sample << ", day " << day << std::endl;
          allMatched = false;
        }
      }
    }
  }
  assert(allMatched);
}

void testChartScoreHistoryMatchesPinnedScoreDataUpdateRules(
    const std::filesystem::path &root) {
  const auto path = root / "chart-score-history" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());
  auto db = openDatabase(path);
  const auto meta = sampleMeta(root, "chart-score-history");
  const std::string prefix =
      "INSERT INTO scores (chart_sha256, ln_mode, score, max_score, "
      "max_combo, combo_break, pgreat, great, good, bad, poor, kpoor, fast, "
      "slow, final_gauge, clear_type, ruleset_version, eligibility, "
      "provenance_json, score_source, created_at) VALUES ('" +
      meta.SHA256 + "', 2, ";
  const std::string suffix =
      ", 200, 80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 75.0, 0, 0, 2, '" +
      std::string(kLegacyProvenanceJson) + "', ";
  // ScoreData.update() retains judgement counts only when an EX score is
  // strictly improved, while PlayDataAccessor refreshes its date every play.
  execOrAbort(db.get(), prefix + "150" + suffix +
                            "0, '2024-01-02 03:04:05')");
  execOrAbort(db.get(),
              "UPDATE scores SET pgreat=70, great=10, good=4, bad=3, poor=2 "
              "WHERE id=1");
  execOrAbort(db.get(), prefix + "120" + suffix +
                            "0, '2025-06-07 08:09:10')");
  // ScoreData.getExscore() derives its value from PGREAT/GREAT, not from
  // Aso's denormalized score column. Keep this deliberately inconsistent row
  // to ensure the reconstruction follows the source access path.
  execOrAbort(db.get(),
              "UPDATE scores SET clear_type=1, score=200, pgreat=50, great=0 "
              "WHERE id=2");
  execOrAbort(db.get(),
              "UPDATE scores SET play_duration_seconds=500 WHERE id=1");
  execOrAbort(db.get(),
              "UPDATE scores SET play_duration_seconds=61 WHERE id=2");
  execOrAbort(db.get(), prefix + "200" + suffix +
                            "1, '2026-01-01 00:00:00')");
  assert(execFailsConstraint(
      db.get(), "UPDATE scores SET play_duration_seconds=-1 WHERE id=1"));
  assert(execFailsConstraint(
      db.get(),
      "UPDATE scores SET play_duration_seconds=" +
          std::to_string(
              ScoreStageProvenance::kMaximumPlayDurationSeconds + 1) +
          " WHERE id=1"));
  const int expectedLastPlayed = queryInt(
      db.get(), "SELECT CAST(strftime('%s', '2025-06-07 08:09:10') AS INTEGER)");
  db.reset();

  CoursePlaySession courseSession;
  courseSession.courseId = 91;
  courseSession.courseName = "Player history course";
  courseSession.constraintJson = "[]";
  courseSession.entries.push_back({.meta = meta});
  courseSession.courseKey = course_identity::makeCourseKey(courseSession);
  ScoreProvenance courseProvenance = sampleProvenance("player-history-course");
  courseProvenance.stages.front().playDurationSeconds = 42;
  assert(helper.SaveCourseScore(courseSession, sampleState(30, 4), 1, 1,
                                courseProvenance));

  // Schema-v5 course proofs predate stage durations but retain chart hashes.
  // PlayerData history must recover that duration from the completed chart
  // catalog instead of permanently omitting pre-upgrade course playtime.
  auto legacyCourseProof = nlohmann::json::parse(
      serializeScoreProvenance(courseProvenance));
  legacyCourseProof["schemaVersion"] =
      ScoreProvenance::kPlayDurationSchemaVersion - 1;
  legacyCourseProof["stages"][0].erase("playDurationSeconds");
  {
    auto scores = openDatabase(path);
    SqliteStatementHandle update;
    assert(prepareSqliteStatement(
               scores.get(),
               "UPDATE course_scores SET provenance_json=? WHERE id=1",
               update) == SQLITE_OK);
    const std::string encoded = legacyCourseProof.dump();
    assert(sqlite3_bind_text(update.get(), 1, encoded.c_str(),
                             static_cast<int>(encoded.size()),
                             SQLITE_TRANSIENT) == SQLITE_OK);
    assert(sqlite3_step(update.get()) == SQLITE_DONE);
  }
  const auto chartPath = root / "chart-score-history" / "chart.db";
  {
    auto charts = openDatabase(chartPath);
    execOrAbort(charts.get(),
                "CREATE TABLE chart_meta(path TEXT, md5 TEXT, sha256 TEXT, "
                "length INTEGER, source_priority INTEGER, "
                "source_archive_size INTEGER)");
    const auto &stage = courseProvenance.stages.front();
    execOrAbort(charts.get(),
                "INSERT INTO chart_meta VALUES ('course.bms','" +
                    stage.chartMd5 + "','" + stage.chartSha256 +
                    "',42999999,0,0)");
  }
  helper.SetChartDatabasePath(chartPath);

  const auto history = helper.LoadChartScoreHistory(meta, 2);
  assert(history.has_value());
  assert(history->score == 150 && history->maxScore == 200 &&
         history->totalNotes == 100);
  assert((history->judgementCounts == std::array<int, 5>{70, 10, 4, 3, 2}));
  assert(history->lastPlayedUnixSeconds == expectedLastPlayed);

  const auto player = helper.LoadPlayerScoreHistory();
  assert(player.playCount == 3 && player.clearCount == 2);
  assert((player.judgementCounts == std::array<int, 5>{150, 14, 4, 3, 2}));
  assert(player.playDurationSeconds == 603);
  assert(helper.LoadPlayerScoreHistory().playDurationSeconds == 603);
  {
    auto charts = openDatabase(chartPath);
    execOrAbort(charts.get(), "UPDATE chart_meta SET length=52000000");
  }
  assert(helper.LoadPlayerScoreHistory().playDurationSeconds == 613);
  {
    auto scores = openDatabase(path);
    execOrAbort(scores.get(), "DELETE FROM scores WHERE score_source=1");
  }
  assert(helper.LoadPlayerScoreHistory().playCount == 3);
  {
    auto scores = openDatabase(path);
    execOrAbort(scores.get(), "DELETE FROM course_scores");
  }
  assert(helper.LoadPlayerScoreHistory().playCount == 2);
}

ScoreProvenance durationProvenance(const bms_parser::ChartMeta &meta) {
  ScoreProvenanceBuildInput input;
  input.chartMeta = meta;
  input.longNoteMode = meta.LnMode;
  input.judgeRankSource = JudgeRankSource::Chart;
  input.sourceJudgeRank = meta.Rank;
  input.effectiveJudgeWindows = {
      {PGreat, {-10'000, 10'000}}, {Great, {-30'000, 30'000}},
      {Good, {-75'000, 75'000}},   {Bad, {-200'000, 200'000}},
      {Kpoor, {-1'000'000, 0}},
  };
  input.totalNotes = meta.TotalNotes;
  input.effectiveGaugeTotal = 176.0;
  input.ruleset = RulesetDescriptor::Current();
  return makeScoreProvenance(input);
}

void testPlayerHistoryUsesPinnedLastPlayableNoteDuration(
    const std::filesystem::path &root) {
  const auto path = root / "player-history-play-duration" / "score.db";
  ScoreRepository helper(path);
  auto meta = sampleMeta(root, "player-history-play-duration");
  meta.PlayLength = 12'999'999;

  assert(helper.SaveScore(meta, sampleState(20, 5), durationProvenance(meta)));
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT play_duration_seconds FROM scores") ==
         12);
  db.reset();
  assert(helper.LoadPlayerScoreHistory().playDurationSeconds == 12);
}

bms_parser::ChartMeta seedDurationMigrationScore(
    const std::filesystem::path &scorePath, int version) {
  auto meta = sampleMeta(scorePath.parent_path(), "chart");
  meta.PlayLength = 12'999'999;

  ScoreRepository bootstrap(scorePath);
  assert(bootstrap.SaveScore(meta, sampleState(20, 5),
                             durationProvenance(meta)));
  auto scores = openDatabase(scorePath);
  execOrAbort(scores.get(), "UPDATE scores SET play_duration_seconds=0");
  execOrAbort(scores.get(), "PRAGMA user_version = " + std::to_string(version));
  return meta;
}

void createDurationChartTable(sqlite3 *charts) {
  execOrAbort(charts,
              "CREATE TABLE chart_meta(path TEXT, md5 TEXT, sha256 TEXT, "
              "length INTEGER, source_priority INTEGER, "
              "source_archive_size INTEGER)");
}

void testIndexedDurationBackfill(const std::filesystem::path &root) {
  const auto scorePath = root / "indexed-duration" / "score.db";
  const auto chartPath = root / "indexed-duration" / "chart.db";
  const auto meta = seedDurationMigrationScore(scorePath, 12);
  {
    auto charts = openDatabase(chartPath);
    createDurationChartTable(charts.get());
    execOrAbort(charts.get(),
        "PRAGMA user_version=17;"
        "CREATE INDEX by_sha ON chart_meta(sha256);"
        "CREATE INDEX by_md5 ON chart_meta(md5);"
        "CREATE INDEX by_path ON chart_meta(path);"
        "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<512) "
        "INSERT INTO chart_meta SELECT 'unused/'||i, '', '', 0, 0, 0 FROM n;"
        "INSERT INTO chart_meta VALUES "
        "('a.bms','','',1000000,0,0),"
        "('Documents/BMS/b.bms','','',2000000,0,0),"
        "('md5.bms','" + meta.MD5 + "','',3000000,1,0),"
        "('sha.bms','','" + meta.SHA256 + "',4000000,2,0)");
  }
  auto scores = openDatabase(scorePath);
  struct Work { int updates = 0, scans = 0; } work;
  sqlite3_trace_v2(scores.get(), SQLITE_TRACE_PROFILE,
      [](unsigned, void *count, void *raw, void *) {
        auto *statement = static_cast<sqlite3_stmt *>(raw);
        const auto *sql = sqlite3_sql(statement);
        if (sql && std::string_view(sql).starts_with("UPDATE scores SET play_duration_seconds")) {
          auto &stats = *static_cast<Work *>(count);
          ++stats.updates;
          stats.scans += sqlite3_stmt_status(statement, SQLITE_STMTSTATUS_FULLSCAN_STEP, 0);
        }
        return 0;
      }, &work);
  const auto check = [&](const std::string &path, const std::string &md5,
                         const std::string &sha, int expected) {
    execOrAbort(scores.get(), "BEGIN IMMEDIATE; UPDATE scores SET chart_path='" + path +
        "', chart_md5='" + md5 + "', chart_sha256='" + sha + "'");
    assert(score_repository_detail::EnsureSchemaOnConnection(scores.get(), chartPath));
    assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") == expected);
    execOrAbort(scores.get(), "ROLLBACK");
  };
  check("Documents/BMS/a.bms", "", "", 1);
  check("b.bms", "", "", 2);
  check("documents/bms/a.bms", "", "", 0);
  check("a.bms", meta.MD5, "", 3);
  check("a.bms", meta.MD5, meta.SHA256, 4);
  check("a.bms", meta.MD5, std::string(64, 'f'), 0);
  sqlite3_trace_v2(scores.get(), 0, nullptr, nullptr);
  assert(work.updates == 6 && work.scans < 512);
}

void testUpgradeFromVersion11BackfillsLocalPlayDuration(
    const std::filesystem::path &root) {
  const auto scorePath = root / "version12-play-duration" / "score.db";
  const auto chartPath = root / "version12-play-duration" / "chart.db";
  const auto meta = seedDurationMigrationScore(scorePath, 11);
  {
    auto charts = openDatabase(chartPath);
    createDurationChartTable(charts.get());
    execOrAbort(charts.get(),
                "INSERT INTO chart_meta VALUES ('chart.bms','" + meta.MD5 +
                    "','" + meta.SHA256 +
                    "',12999999,0,0)");
  }

  ScoreRepository migrated(scorePath);
  migrated.SetChartDatabasePath(chartPath);
  assert(migrated.EnsureSchema());
  auto scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") ==
         12);
  // The runtime connection must not participate in chart transactions.
  auto charts = openDatabase(chartPath);
  execOrAbort(charts.get(), "BEGIN IMMEDIATE");
  assert(migrated.SaveScore(meta, sampleState(21, 4), durationProvenance(meta)));
  execOrAbort(charts.get(), "ROLLBACK");

  // A caller-owned attachment, on the other hand, must outlive the migration.
  execOrAbort(scores.get(), "ATTACH DATABASE '" + chartPath.string() +
                                "' AS score_migration_chart; BEGIN IMMEDIATE; "
                                "PRAGMA user_version=12");
  assert(score_repository_detail::EnsureSchemaOnConnection(scores.get(), chartPath));
  execOrAbort(scores.get(), "ROLLBACK");
  assert(queryInt(scores.get(), "SELECT COUNT(*) FROM pragma_database_list "
                                "WHERE name='score_migration_chart'") == 1);
}

int deferredSessionOpens = 0;

int countDeferredSessionOpen(sqlite3 *, char **, const sqlite3_api_routines *) {
  ++deferredSessionOpens;
  return SQLITE_OK;
}

void testVersion13RetriesDurationBackfillAfterChartMetadataRebuild(
    const std::filesystem::path &root) {
  const auto scorePath = root / "version13-duration-retry" / "score.db";
  const auto chartPath = root / "version13-duration-retry" / "chart.db";
  const auto meta = seedDurationMigrationScore(scorePath, 11);
  {
    auto charts = openDatabase(chartPath);
    createDurationChartTable(charts.get());
    // During a rebuild, a matching row can still contain the old duration.
    execOrAbort(charts.get(),
                "INSERT INTO chart_meta VALUES ('chart.bms','" + meta.MD5 +
                    "','" + meta.SHA256 + "',99000000,0,0)");
    execOrAbort(charts.get(),
                "CREATE TABLE chart_meta_rebuild_state(required INTEGER)");
    execOrAbort(charts.get(),
                "INSERT INTO chart_meta_rebuild_state VALUES (1)");
  }

  ScoreRepository migrated(scorePath);
  migrated.SetChartDatabasePath(chartPath);
  assert(migrated.EnsureSchema());
  auto scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") == 12);
  assert(score_migration::durationBackfillPending(scorePath));
  for (const auto *marker : {"score_v14_migration_state", "score_v15_migration_state",
                             "score_v15_perfect_migration_state", "score_data_repair_state"}) {
    execOrAbort(scores.get(), std::string("BEGIN; DELETE FROM ") + marker);
    assert(!score_migration::durationBackfillPending(scores.get()));
    execOrAbort(scores.get(), "ROLLBACK");
  }
  assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") ==
         0);
  scores.reset();

  deferredSessionOpens = 0;
  assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(
             countDeferredSessionOpen)) == SQLITE_OK);
  for (int repeat = 0; repeat < 3; ++repeat) {
    assert(migrated.LoadPlayerScoreHistory().playDurationSeconds == 0);
  }
  sqlite3_cancel_auto_extension(reinterpret_cast<void (*)()>(
      countDeferredSessionOpen));
  assert(deferredSessionOpens == 0);

  // A new play while version 12 is pending has an authoritative duration.
  auto played = meta;
  played.PlayLength = 33'000'000;
  assert(migrated.SaveScore(played, sampleState(21, 4),
                            durationProvenance(played)));
  {
    auto charts = openDatabase(chartPath);
    execOrAbort(charts.get(), "UPDATE chart_meta SET length = 12999999");
    execOrAbort(charts.get(),
                "UPDATE chart_meta_rebuild_state SET required = 0");
  }
  ++score_migration::completedScans;
  assert(migrated.LoadPlayerScoreHistory().playDurationSeconds == 45);
  assert(migrated.EnsureSchema());
  scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(scores.get(),
                  "SELECT play_duration_seconds FROM scores WHERE id=1") == 12);
  assert(queryInt(scores.get(),
                  "SELECT play_duration_seconds FROM scores WHERE id=2") == 33);
}

void testVersion13RetriesDurationBackfillAfterEmptyChartLibrary(
    const std::filesystem::path &root) {
  const auto scorePath = root / "version13-duration-empty-library" / "score.db";
  const auto chartPath = root / "version13-duration-empty-library" / "chart.db";
  seedDurationMigrationScore(scorePath, 12);
  {
    auto charts = openDatabase(chartPath);
    createDurationChartTable(charts.get());
  }

  ScoreRepository migrated(scorePath);
  migrated.SetChartDatabasePath(chartPath);
  assert(migrated.EnsureSchema());
  auto scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") == 12);
  assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") ==
         0);
  scores.reset();

  {
    auto charts = openDatabase(chartPath);
    execOrAbort(charts.get(),
                "CREATE TABLE chart_meta_rebuild_state(required INTEGER)");
    execOrAbort(charts.get(),
                "INSERT INTO chart_meta_rebuild_state VALUES (0)");
  }
  assert(migrated.EnsureSchema());
  scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") ==
         0);
}

void testVersion13RetriesDurationBackfillAfterChartAttachFailure(
    const std::filesystem::path &root) {
  const auto scorePath = root / "version13-duration-attach-failure" / "score.db";
  const auto chartPath = root / "version13-duration-attach-failure" / "chart.db";
  const auto meta = seedDurationMigrationScore(scorePath, 12);
  std::filesystem::create_directories(chartPath);

  ScoreRepository migrated(scorePath);
  migrated.SetChartDatabasePath(chartPath);
  assert(migrated.EnsureSchema());
  auto scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") == 12);
  assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") ==
         0);
  scores.reset();

  std::filesystem::remove_all(chartPath);
  {
    auto charts = openDatabase(chartPath);
    createDurationChartTable(charts.get());
    execOrAbort(charts.get(),
                "INSERT INTO chart_meta VALUES ('chart.bms','" + meta.MD5 +
                    "','" + meta.SHA256 + "',12999999,0,0)");
  }
  assert(migrated.EnsureSchema());
  scores = openDatabase(scorePath);
  assert(queryInt(scores.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") ==
         12);
}

int *activeSummaryRebuildCount = nullptr;

int traceSummaryRebuild(unsigned mask, void *context, void *rawStatement, void *) {
  if (mask == SQLITE_TRACE_STMT && rawStatement != nullptr) {
    const char *sql = sqlite3_sql(static_cast<sqlite3_stmt *>(rawStatement));
    if (sql != nullptr && std::string_view(sql) ==
                              "DELETE FROM score_sha256_best_score_cache") {
      ++*static_cast<int *>(context);
    }
  }
  return 0;
}

int installSummaryRebuildTrace(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT, traceSummaryRebuild,
                         activeSummaryRebuildCount);
}

void testDeferredDurationMigrationRebuildsSummariesOnlyOnce(
    const std::filesystem::path &root) {
  for (const bool historicalOnly : {false, true}) {
    const auto label = historicalOnly ? "deferred-historic" : "deferred-current";
    const auto scorePath = root / label / "score.db";
    const auto chartPath = root / label / "chart.db";
    const auto meta = sampleMeta(root, label);
    {
      ScoreRepository bootstrap(scorePath);
      assert(bootstrap.SaveScore(meta, sampleState(20, 5), sampleProvenance(label)));
      auto scores = openDatabase(scorePath);
      execOrAbort(scores.get(), "UPDATE scores SET play_duration_seconds=0");
      if (historicalOnly) {
        execOrAbort(scores.get(), "UPDATE scores SET ruleset_version=3, "
            "provenance_json=json_set(provenance_json,'$.ruleset.version',3)");
      }
      execOrAbort(scores.get(), "ALTER TABLE course_scores DROP COLUMN bad_points");
      execOrAbort(scores.get(), "PRAGMA user_version=12");
    }
    {
      auto charts = openDatabase(chartPath);
      createDurationChartTable(charts.get());
      execOrAbort(charts.get(), "CREATE TABLE chart_meta_rebuild_state(required INTEGER)");
      execOrAbort(charts.get(), "INSERT INTO chart_meta_rebuild_state VALUES(1)");
    }
    // A failed outer commit must roll back the BP column, rebuilt cache and
    // completion marker together, allowing the next open to retry all work.
    {
      auto scores = openDatabase(scorePath);
      const auto originalSchema = schemaSnapshot(scores.get());
      const auto originalBest = queryInt(scores.get(),
          "SELECT COUNT(*) FROM score_sha256_best_score_cache");
      sqlite3_commit_hook(scores.get(), [](void *) { return 1; }, nullptr);
      assert(!score_repository_detail::EnsureSchemaOnConnection(scores.get(), chartPath));
      sqlite3_commit_hook(scores.get(), nullptr, nullptr);
      assert(schemaSnapshot(scores.get()) == originalSchema);
      assert(queryInt(scores.get(), "PRAGMA user_version") == 12);
      assert(!columnExists(scores.get(), "course_scores", "bad_points"));
      assert(queryInt(scores.get(), "SELECT COUNT(*) FROM score_sha256_best_score_cache") ==
             originalBest);
    }
    int rebuilds = 0;
    activeSummaryRebuildCount = &rebuilds;
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(installSummaryRebuildTrace)) == SQLITE_OK);
    ScoreRepository repository(scorePath);
    repository.SetChartDatabasePath(chartPath);
    assert(repository.EnsureSchema());
    assert(rebuilds == 1);
    for (int repeat = 0; repeat < 3; ++repeat) {
      assert(repository.EnsureSchema());
      assert(repository.LoadBestScore(meta).has_value() != historicalOnly);
      (void)repository.LoadBestClearRanks();
      assert(rebuilds == 1);
    }
    repository.Shutdown();
    assert(repository.EnsureSchema());
    assert(rebuilds == 1);
    {
      auto scores = openDatabase(scorePath);
      assert(queryInt(scores.get(), "PRAGMA user_version") == 12);
      assert(columnExists(scores.get(), "course_scores", "bad_points"));
      assert(queryInt(scores.get(), "SELECT completed FROM score_v14_migration_state") == 1);
      assert(queryInt(scores.get(), "SELECT COUNT(*) FROM scores") == 1);
      assert(queryInt(scores.get(), "SELECT COUNT(*) FROM score_sha256_best_score_cache") ==
             (historicalOnly ? 0 : 1));
    }
    {
      auto charts = openDatabase(chartPath);
      execOrAbort(charts.get(), "INSERT INTO chart_meta VALUES('chart.bms','" +
          meta.MD5 + "','" + meta.SHA256 + "',12999999,0,0)");
      execOrAbort(charts.get(), "UPDATE chart_meta_rebuild_state SET required=0");
    }
    assert(repository.EnsureSchema());
    assert(rebuilds == 1);
    auto scores = openDatabase(scorePath);
    assert(queryInt(scores.get(), "PRAGMA user_version") == ScoreRepository::kCurrentSchemaVersion);
    assert(queryInt(scores.get(), "SELECT play_duration_seconds FROM scores") == 12);
    sqlite3_reset_auto_extension();
    activeSummaryRebuildCount = nullptr;
    repository.Shutdown();
    execOrAbort(scores.get(), "CREATE TABLE sentinel(value TEXT NOT NULL)");
    execOrAbort(scores.get(), "INSERT INTO sentinel VALUES('completion-schema')");
    execOrAbort(scores.get(), "DROP TABLE score_v14_migration_state");
    execOrAbort(scores.get(), "CREATE TABLE score_v14_migration_state(completed TEXT)");
    execOrAbort(scores.get(), "INSERT INTO score_v14_migration_state VALUES('1')");
    scores.reset();
    expectScoreSchemaRejectedWithoutMutation(scorePath);
  }
}

void testProjectedRetryUpdatesSummaryCachesOnce(
    const std::filesystem::path &root) {
  const auto path = root / "projected-score-summary-once" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(),
                "CREATE TABLE projection_insert_audit(value INTEGER)");
    execOrAbort(db.get(), "CREATE TRIGGER projection_insert_audit_after_insert "
                          "AFTER INSERT ON scores BEGIN INSERT INTO "
                          "projection_insert_audit VALUES (1); END");
  }

  const auto pending = samplePendingScore(root, "projected-score-summary-once",
                                          4, "2026-07-14 04:05:06");
  const std::uint64_t revisionBefore = helper.GetRevision();
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::Inserted);
  const std::uint64_t revisionAfterInsert = helper.GetRevision();
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::AlreadyPresent);

  assert(revisionAfterInsert == revisionBefore + 1);
  assert(helper.GetRevision() == revisionAfterInsert);
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM projection_insert_audit") ==
         1);
  assert(queryInt(db.get(),
                  "SELECT COUNT(*) FROM score_sha256_clear_rank_cache") == 1);
  assert(queryInt(db.get(),
                  "SELECT COUNT(*) FROM score_sha256_best_score_cache") == 1);
  assert(queryInt(db.get(),
                  "SELECT score_id FROM score_sha256_best_score_cache") == 1);
  assert(
      queryInt(db.get(), "SELECT score FROM score_sha256_best_score_cache") ==
      pending.score.score);
}

void testBestScoreLoadsKpoorInclusiveBadPoints(
    const std::filesystem::path &root) {
  const auto path = root / "best-score-ir-bp" / "score.db";
  ScoreRepository helper(path);
  auto pending = samplePendingScore(root, "best-score-ir-bp", 14,
                                    "2026-07-18 12:34:56");
  pending.score.bad = 14;
  pending.score.poor = 8;
  pending.score.kPoor = 40;
  pending.score.comboBreak = 22;
  pending.score.good = 48;
  pending.score.badPoints = 67; // Includes five unplayed notes at failure.
  pending.score.fast = 23;
  pending.score.slow = 29;
  pending.score.longNoteMode = 2;
  pending.averageJudgeMicros = 20'000;
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::Inserted);
  assert(helper.SaveProjectedScore(pending).status ==
         result_persistence::ProjectionStatus::AlreadyPresent);

  auto metricBest = samplePendingScore(root, "best-score-ir-bp", 15,
                                       "2026-07-18 12:35:56", 10, 5);
  metricBest.score.bad = 2;
  metricBest.score.poor = 1;
  metricBest.score.good = 22;
  metricBest.score.badPoints = 63; // Three misses plus sixty unplayed notes.
  metricBest.score.longNoteMode = 2;
  metricBest.averageJudgeMicros = 10'000;
  assert(helper.SaveProjectedScore(metricBest).status ==
         result_persistence::ProjectionStatus::Inserted);

  const auto best = helper.LoadBestScore(sampleMeta(root, "best-score-ir-bp"),
                                         std::nullopt, std::nullopt, 2);
  assert(best.has_value());
  assert(best->comboBreak == 22);
  assert(best->badPoints == 67);
  assert(best->fast == 23 && best->slow == 29);

  const auto selectorBest = helper.LoadBestScores().bestForHash(
      pending.score.chartSha256, pending.score.longNoteMode);
  assert(selectorBest.has_value());
  assert(selectorBest->score == pending.score.score);
  assert(selectorBest->badPoints == 63);
  assert(selectorBest->averageJudgeMicros == 10'000);
  assert(selectorBest->fast == 23 && selectorBest->slow == 29);
}

void testBestScoreCanFilterExactRuleset(const std::filesystem::path &root) {
  const auto path = root / "best-score-ruleset-filter" / "score.db";
  ScoreRepository helper(path);
  auto lr2 = samplePendingScore(root, "best-score-ruleset-filter", 15,
                                "2026-07-18 12:34:56", 20, 5);
  auto beatoraja = samplePendingScore(root, "best-score-ruleset-filter", 16,
                                     "2026-07-18 12:35:56", 40, 5);
  beatoraja.score.provenance.ruleset =
      RulesetDescriptor::For(GameplayRuleset::Beatoraja);
  beatoraja.score.provenance.stages.front().candidateSelection =
      gameplay::CandidateSelectionMode::Lowest;
  beatoraja.score.provenance.eligibility =
      scoreEligibilityForProvenance(beatoraja.score.provenance);
  assert(helper.SaveProjectedScore(lr2).status ==
         result_persistence::ProjectionStatus::Inserted);
  assert(helper.SaveProjectedScore(beatoraja).status ==
         result_persistence::ProjectionStatus::Inserted);

  const auto meta = sampleMeta(root, "best-score-ruleset-filter");
  const auto overall = helper.LoadBestScore(meta, std::nullopt, std::nullopt, 2);
  assert(overall.has_value() && overall->score == beatoraja.score.score);
  const auto lr2Best = helper.LoadBestScoreForRuleset(
      meta, RulesetDescriptor::For(GameplayRuleset::LR2), 2);
  assert(lr2Best.has_value() && lr2Best->score == lr2.score.score);
}

void testPreviousBestExcludesExactAttemptAtSameTimestamp(
    const std::filesystem::path &root) {
  const auto path = root / "previous-best-exact-attempt" / "score.db";
  ScoreRepository helper(path);
  const std::string sharedTimestamp = "2026-07-14 05:06:07";
  const auto previous = samplePendingScore(root, "previous-best-exact-attempt",
                                           5, sharedTimestamp, 30, 0);
  const auto current = samplePendingScore(root, "previous-best-exact-attempt",
                                          6, sharedTimestamp, 40, 0);
  assert(helper.SaveProjectedScore(previous).status ==
         result_persistence::ProjectionStatus::Inserted);
  assert(helper.SaveProjectedScore(current).status ==
         result_persistence::ProjectionStatus::Inserted);

  const auto meta = sampleMeta(root, "previous-best-exact-attempt");
  const auto best = helper.LoadBestScore(meta);
  assert(best.has_value() && best->score == current.score.score);

  const auto excludingCurrent =
      helper.LoadBestScore(meta, std::nullopt, current.attemptId);
  assert(excludingCurrent.has_value());
  assert(excludingCurrent->score == previous.score.score);
  assert(excludingCurrent->createdAt == sharedTimestamp);

  const auto withBothFilters = helper.LoadBestScore(
      meta, std::string("2026-07-14 05:06:08"), current.attemptId);
  assert(withBothFilters.has_value());
  assert(withBothFilters->score == previous.score.score);

  RhythmState legacyState = sampleState(35, 0);
  assert(helper.SaveScore(meta, legacyState,
                          sampleProvenance("previous-best-legacy-null")));
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(), "UPDATE scores SET created_at='" + sharedTimestamp +
                              "' WHERE attempt_id IS NULL");
  }
  const auto legacyFallback =
      helper.LoadBestScore(meta, std::nullopt, current.attemptId);
  assert(legacyFallback.has_value());
  assert(legacyFallback->score == legacyState.getScore());
  assert(legacyFallback->createdAt == sharedTimestamp);
}

void testReplayComparisonsStayBeforeTheRecordedAttempt(
    const std::filesystem::path &root) {
  const std::string chart = "historical-replay-best";
  ScoreRepository scores(root / chart / "score.db");
  const std::string time = "2026-07-14 05:06:07";
  auto lamp = samplePendingScore(root, chart, 81, "2026-07-14 05:06:06", 20, 5);
  lamp.score.comboBreak = 1;
  lamp.score.clearType = kClearTypeHardClearRank;
  auto best = samplePendingScore(root, chart, 82, time, 30, 5);
  best.score.comboBreak = 1;
  best.score.clearType = kClearTypeNormalClearRank;
  auto current = samplePendingScore(root, chart, 83, time, 35, 5);
  current.score.comboBreak = 1;
  auto future = samplePendingScore(root, chart, 84, time, 40, 5);
  future.score.comboBreak = 1;
  future.score.clearType = kClearTypeExHardClearRank;
  for (const auto &row : {lamp, best, current, future}) {
    assert(scores.SaveProjectedScore(row).status ==
           result_persistence::ProjectionStatus::Inserted);
  }
  const auto meta = sampleMeta(root, chart);
  ReplayData replay;
  replay.createdAt = time;
  replay.resultAttemptId = current.attemptId;
  const auto previousScore = result_presentation::previousBestForReplayChart(scores, meta, replay);
  const auto previousLamp = result_presentation::previousLampBestForReplayChart(scores, meta, replay);
  assert(previousScore && previousScore->attemptId == best.attemptId);
  assert(previousLamp && previousLamp->attemptId == lamp.attemptId);
  assert(scores.LoadBestScore(meta)->attemptId == future.attemptId);
  // Record recall can have no replay file. Its durable attempt still owns the
  // history boundary, even though replayResult is false in the real scene.
  result_history_fixture::ResultScene scene{{scores}};
  scene.local.meta = meta;
  scene.local.modernReplayAttemptId = current.attemptId;
  scene.loadPreviousBest();
  assert(scene.local.previousBest && scene.local.previousBest->attemptId == best.attemptId);
  assert(scene.local.previousLampBest && scene.local.previousLampBest->attemptId == lamp.attemptId);

  result_history_fixture::ResultScene::Local::Persistence::Attempt attempt;
  attempt.result.attemptId = current.attemptId;
  scene.local.modernReplayAttemptId.reset();
  scene.local.persistenceOptions.chartAttempt = &attempt;
  scene.local.persistenceOptions.chartOutcome.emplace();
  scene.local.previousBestLoaded = false;
  scene.loadPreviousBest();
  assert(scene.local.previousBest && scene.local.previousBest->attemptId == best.attemptId);
  assert(scene.local.previousLampBest && scene.local.previousLampBest->attemptId == lamp.attemptId);

  scene.local.previousBestLoaded = false;
  scene.local.persistenceOptions.chartOutcome.reset();
  scene.local.currentScoreDateUnixSeconds = 1'700'000'000;
  scene.loadPreviousBest();
  assert(scene.local.previousBest && scene.local.previousBest->attemptId == future.attemptId);
  // A missing projection uses its known time rather than the latest best.
  replay.resultAttemptId = "not-projected";
  replay.createdAt = "2026-07-14 05:06:07";
  const auto fallback = result_presentation::previousBestForReplayChart(scores, meta, replay);
  assert(fallback && fallback->attemptId == lamp.attemptId);
  replay.createdAt.clear();
  assert(!result_presentation::previousBestForReplayChart(scores, meta, replay));
  replay.resultAttemptId.reset();
  assert(!result_presentation::previousLampBestForReplayChart(scores, meta, replay));
  // Legacy replays retain their exclusive timestamp cutoff.
  replay.createdAt = "2026-07-14 05:06:07";
  assert(result_presentation::previousBestForReplayChart(scores, meta, replay)->attemptId == lamp.attemptId);
  replay.resultAttemptId = lamp.attemptId;
  assert(!result_presentation::previousBestForReplayChart(scores, meta, replay));
  assert(!result_presentation::previousLampBestForReplayChart(scores, meta, replay));
}

void testBestClearScoreIsIndependentFromBestScore(
    const std::filesystem::path &root) {
  const auto path = root / "best-clear-separate-from-score" / "score.db";
  ScoreRepository helper(path);
  auto bestScore = samplePendingScore(root, "best-clear-separate-from-score",
                                      21, "2026-07-14 05:06:07", 40, 5);
  bestScore.score.comboBreak = 1;
  bestScore.score.clearType = kClearTypeNormalClearRank;
  bestScore.score.finalGauge = 82.0F;
  auto bestLamp = samplePendingScore(root, "best-clear-separate-from-score",
                                     22, "2026-07-14 05:05:07", 20, 5);
  bestLamp.score.comboBreak = 1;
  bestLamp.score.clearType = kClearTypeHardClearRank;
  bestLamp.score.finalGauge = 100.0F;
  assert(helper.SaveProjectedScore(bestScore).status ==
         result_persistence::ProjectionStatus::Inserted);
  assert(helper.SaveProjectedScore(bestLamp).status ==
         result_persistence::ProjectionStatus::Inserted);

  const auto meta = sampleMeta(root, "best-clear-separate-from-score");
  const auto score = helper.LoadBestScore(meta);
  const auto lamp = helper.LoadBestClearScore(meta);
  assert(score.has_value() && score->score == bestScore.score.score &&
         score->clearType == kClearTypeNormalClearRank);
  assert(lamp.has_value() && lamp->score == bestLamp.score.score &&
         lamp->clearType == kClearTypeHardClearRank &&
         lamp->finalGauge == 100.0F);
}

void testBestClearScoreUsesPresentableLocalLamp(
    const std::filesystem::path &root) {
  const auto path = root / "best-clear-local-lamp" / "score.db";
  ScoreRepository helper(path);
  auto local = samplePendingScore(root, "best-clear-local-lamp", 23,
                                  "2026-07-14 05:05:07", 20, 5);
  local.score.comboBreak = 1;
  local.score.clearType = kClearTypeHardClearRank;
  local.score.finalGauge = 100.0F;
  auto imported = samplePendingScore(root, "best-clear-local-lamp", 24,
                                     "2026-07-14 05:06:07", 40, 5);
  imported.score.comboBreak = 1;
  imported.score.clearType = kClearTypeFullComboRank;
  assert(helper.SaveProjectedScore(local).status ==
         result_persistence::ProjectionStatus::Inserted);
  assert(helper.SaveProjectedScore(imported).status ==
         result_persistence::ProjectionStatus::Inserted);
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(), "UPDATE scores SET score_source=1 WHERE attempt_id='" +
                              imported.attemptId + "'");
  }

  const auto meta = sampleMeta(root, "best-clear-local-lamp");
  const auto lamp = helper.LoadBestClearScore(meta);
  assert(lamp.has_value() && lamp->score == local.score.score &&
         lamp->clearType == kClearTypeHardClearRank &&
         lamp->finalGauge == 100.0F);

  ReplayData replay;
  replay.createdAt = "2026-07-14 05:07:07";
  const auto previous =
      result_presentation::previousLampBestForReplayChart(helper, meta, replay);
  assert(previous.has_value() &&
         previous->clearType == kClearTypeHardClearRank &&
         previous->finalGauge == 100.0F);
}

void testProjectedScoreValidatesStoredTypesAndCanonicalProvenance(
    const std::filesystem::path &root) {
  const auto assertCorruptionConflicts =
      [&](const std::string &name, int suffix, const std::string &mutation) {
        const auto path = root / name / "score.db";
        ScoreRepository helper(path);
        const auto pending =
            samplePendingScore(root, name, suffix, "2026-07-14 06:07:08");
        assert(helper.SaveProjectedScore(pending).status ==
               result_persistence::ProjectionStatus::Inserted);
        const std::uint64_t revisionAfterInsert = helper.GetRevision();
        helper.Shutdown();
        {
          auto db = openDatabase(path);
          execOrAbort(db.get(), mutation);
        }
        const auto retry = helper.SaveProjectedScore(pending);
        assert(retry.status ==
               result_persistence::ProjectionStatus::IntegrityConflict);
        assert(!retry.diagnostic.empty());
        assert(helper.GetRevision() == revisionAfterInsert);
      };

  assertCorruptionConflicts("projected-score-type-corruption", 7,
                            "UPDATE scores SET final_gauge='not-a-real' WHERE "
                            "attempt_id IS NOT NULL");
  assertCorruptionConflicts(
      "projected-score-float-roundtrip-corruption", 8,
      "UPDATE scores SET final_gauge=final_gauge+0.000000000001 WHERE "
      "attempt_id IS NOT NULL");
  assertCorruptionConflicts(
      "projected-score-indexed-provenance-corruption", 9,
      "UPDATE scores SET ruleset_version=ruleset_version+1 WHERE attempt_id IS "
      "NOT NULL");
  assertCorruptionConflicts(
      "projected-score-json-corruption", 10,
      "UPDATE scores SET provenance_json=' ' || provenance_json WHERE "
      "attempt_id IS NOT NULL");
}

void testUnrelatedScoreConstraintIsStorageFailure(
    const std::filesystem::path &root) {
  const auto path = root / "projected-score-unrelated-constraint" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(), "CREATE UNIQUE INDEX unique_score_title_for_test ON "
                          "scores(chart_title)");
  }
  const auto first = samplePendingScore(
      root, "projected-score-unrelated-constraint", 10, "2026-07-14 07:08:09");
  auto second = first;
  second.attemptId = scoreAttemptId(11);
  second.replayId = 12;
  assert(helper.SaveProjectedScore(first).status ==
         result_persistence::ProjectionStatus::Inserted);
  const std::uint64_t revisionAfterInsert = helper.GetRevision();
  const auto outcome = helper.SaveProjectedScore(second);
  assert(outcome.status ==
         result_persistence::ProjectionStatus::StorageFailure);
  assert(!outcome.diagnostic.empty());
  assert(helper.GetRevision() == revisionAfterInsert);
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores WHERE attempt_id='" +
                                second.attemptId + "'") == 0);
}

void testAttemptIdentityShadowConstraintIsStorageFailure(
    const std::filesystem::path &root) {
  const auto path =
      root / "projected-score-attempt-shadow-constraint" / "score.db";
  ScoreRepository helper(path);
  const auto first =
      samplePendingScore(root, "projected-score-attempt-shadow-constraint", 13,
                         "2026-07-14 09:10:11");
  assert(helper.SaveProjectedScore(first).status ==
         result_persistence::ProjectionStatus::Inserted);
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(),
                "ALTER TABLE scores ADD COLUMN attempt_id_shadow TEXT NOT "
                "NULL DEFAULT 'shared'");
    execOrAbort(db.get(),
                "CREATE UNIQUE INDEX unique_attempt_id_shadow_for_test ON "
                "scores(attempt_id_shadow)");
  }

  auto second = first;
  second.attemptId = scoreAttemptId(14);
  second.replayId = 15;
  const auto outcome = helper.SaveProjectedScore(second);
  assert(outcome.status ==
         result_persistence::ProjectionStatus::StorageFailure);
  assert(outcome.diagnostic.find(
             "UNIQUE constraint failed: scores.attempt_id_shadow") !=
         std::string::npos);
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
}

void testVersion4MigrationPreservesOutcomesAndRows(
    const std::filesystem::path &root) {
  const auto path = root / "migration" / "score.db";
  createVersion4ScoreFixture(path);
  auto before = openDatabase(path);
  const std::string chartBefore = chartOutcome(before.get());
  const std::string courseBefore = courseOutcome(before.get());
  before.reset();

  ScoreRepository helper(path);
  helper.SetChartDatabasePath(scannedEmptyLibrary(root));
  assert(helper.GetDatabasePath() == path);
  assert(helper.EnsureSchema());

  auto migrated = openDatabase(path);
  assert(queryInt(migrated.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(migrated.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(migrated.get(), "SELECT COUNT(*) FROM course_scores") == 1);
  assert(queryInt(migrated.get(),
                  "SELECT bad_points FROM scores WHERE id=1") == 12);
  assert(chartOutcome(migrated.get()) == chartBefore);
  assert(courseOutcome(migrated.get()) == courseBefore);
  for (const std::string table : {"scores", "course_scores"}) {
    assert(columnExists(migrated.get(), table, "ruleset_version"));
    assert(columnExists(migrated.get(), table, "eligibility"));
    assert(columnExists(migrated.get(), table, "provenance_json"));
    assert(queryInt(migrated.get(), "SELECT ruleset_version FROM " + table +
                                        " WHERE id=1") == 0);
    assert(queryInt(migrated.get(),
                    "SELECT eligibility FROM " + table + " WHERE id=1") ==
           static_cast<int>(ScoreEligibility::LegacyUnverified));
    assert(readStoredProvenance(migrated.get(), table, 1) ==
           ScoreProvenance::Legacy());
    assert(queryText(migrated.get(),
                     "SELECT provenance_json FROM " + table + " WHERE id=1") ==
           kLegacyProvenanceJson);
  }
  const std::string firstSchema = schemaSnapshot(migrated.get());
  migrated.reset();

  assert(helper.EnsureSchema());
  auto second = openDatabase(path);
  assert(schemaSnapshot(second.get()) == firstSchema);
  assert(queryInt(second.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(second.get(), "SELECT COUNT(*) FROM course_scores") == 1);
}

void testVersion5MigrationPreservesRawCourseEvidence(
    const std::filesystem::path &root) {
  const auto path = root / "migration-v6" / "score.db";
  createVersion5CourseMigrationFixture(path);
  auto before = openDatabase(path);
  const std::string chartBefore = chartOutcome(before.get());
  const int rowsBefore =
      queryInt(before.get(), "SELECT COUNT(*) FROM course_scores");
  before.reset();

  const std::vector<course_identity::ChartIdentity> md5Charts = {
      {.md5 = std::string(kMd5A)}, {.md5 = std::string(kMd5B)}};
  const std::string raw = legacyCourseKey("Legacy Course", "[]", md5Charts);
  const std::string converted = course_identity::makeCourseKey(md5Charts, "[]");

  ScoreRepository helper(path);
  helper.SetChartDatabasePath(scannedEmptyLibrary(root));
  assert(helper.EnsureSchema());
  auto migrated = openDatabase(path);
  assert(queryInt(migrated.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(columnExists(migrated.get(), "course_scores", "legacy_course_key"));
  assert(columnExists(migrated.get(), "course_scores", "ln_mode"));
  assert(
      indexExists(migrated.get(), "idx_course_scores_key_ln_mode_clear_type"));
  assert(queryInt(migrated.get(), "SELECT COUNT(*) FROM course_scores") ==
         rowsBefore);
  assert(chartOutcome(migrated.get()) == chartBefore);
  assert(queryInt(migrated.get(),
                  "SELECT COUNT(*) FROM course_scores WHERE ln_mode=-1") ==
         rowsBefore);
  assert(queryText(migrated.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=17") ==
         converted);
  assert(
      queryText(
          migrated.get(),
          "SELECT legacy_course_key FROM course_scores WHERE course_id=17") ==
      raw);
  assert(queryText(
             migrated.get(),
             "SELECT legacy_course_key FROM course_scores WHERE course_id=18")
             .empty());
  assert(queryText(migrated.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=19") ==
         "not-a-course-key");
  assert(
      queryText(
          migrated.get(),
          "SELECT legacy_course_key FROM course_scores WHERE course_id=19") ==
      "not-a-course-key");
  assert(queryText(migrated.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=20")
             .empty());
  assert(queryText(
             migrated.get(),
             "SELECT legacy_course_key FROM course_scores WHERE course_id=20")
             .empty());
  const std::string schemaAfterFirstPass = schemaSnapshot(migrated.get());
  migrated.reset();

  assert(helper.EnsureSchema());
  auto second = openDatabase(path);
  assert(schemaSnapshot(second.get()) == schemaAfterFirstPass);
  assert(
      queryText(
          second.get(),
          "SELECT legacy_course_key FROM course_scores WHERE course_id=17") ==
      raw);
}

void testVersion6MigrationIsSavepointSafeAndAtomic(
    const std::filesystem::path &root) {
  const auto failurePath = root / "migration-v6-failure" / "score.db";
  createVersion5CourseMigrationFixture(failurePath);
  {
    auto db = openDatabase(failurePath);
    execOrAbort(db.get(),
                "CREATE TRIGGER fail_v6_course_update BEFORE UPDATE ON "
                "course_scores BEGIN SELECT RAISE(ABORT, 'injected'); END");
  }
  ScoreRepository failing(failurePath);
  assert(!failing.EnsureSchema());
  auto failed = openDatabase(failurePath);
  assert(queryInt(failed.get(), "PRAGMA user_version") == 5);
  assert(!columnExists(failed.get(), "course_scores", "legacy_course_key"));
  assert(!columnExists(failed.get(), "course_scores", "ln_mode"));
  assert(
      !indexExists(failed.get(), "idx_course_scores_key_ln_mode_clear_type"));
  assert(queryText(failed.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=17")
             .starts_with("course:Legacy Course\n"));
}

void testVersion7MigrationRepairsPopulatedScoreSummariesExactlyOnce(
    const std::filesystem::path &root) {
  const auto path = root / "migration-v7-summary-semantics" / "score.db";
  createVersion6StaleScoreSummaryFixture(path);
  {
    auto stale = openDatabase(path);
    assert(queryInt(stale.get(), "PRAGMA user_version") == 6);
    assert(queryInt(stale.get(),
                    "SELECT rank FROM score_sha256_clear_rank_cache WHERE "
                    "chart_sha256='" +
                        std::string(kShaA) + "'") == kClearTypeFullComboRank);
    assert(queryInt(stale.get(),
                    "SELECT clear_rank FROM score_sha256_best_score_cache "
                    "WHERE chart_sha256='" +
                        std::string(kShaA) + "'") == kClearTypeFullComboRank);
  }

  {
    ScoreRepository helper(path);
    helper.SetChartDatabasePath(scannedEmptyLibrary(root));
    assert(helper.EnsureSchema());
  }

  std::string schemaAfterMigration;
  {
    auto migrated = openDatabase(path);
    assert(queryInt(migrated.get(), "SELECT COUNT(*) FROM scores") == 2);
    assert(queryInt(migrated.get(),
                    "SELECT COUNT(*) FROM score_sha256_clear_rank_cache WHERE "
                    "chart_sha256='" +
                        std::string(kShaA) + "'") == 0);
    assert(queryInt(migrated.get(), "PRAGMA user_version") ==
           ScoreRepository::kCurrentSchemaVersion);
    assert(queryInt(migrated.get(),
                    "SELECT COUNT(*) FROM score_sha256_best_score_cache "
                    "WHERE chart_sha256='" +
                        std::string(kShaA) + "'") == 0);
    assert(queryInt(migrated.get(),
                    "SELECT rank FROM score_sha256_clear_rank_cache WHERE "
                    "chart_sha256='" +
                        std::string(kShaB) + "'") == kClearTypeFullComboRank);
    assert(queryInt(migrated.get(),
                    "SELECT clear_rank FROM score_sha256_best_score_cache "
                    "WHERE chart_sha256='" +
                        std::string(kShaB) + "'") == kClearTypeFullComboRank);
    assert(queryInt(migrated.get(),
                    "SELECT clear_type FROM scores WHERE chart_sha256='" +
                        std::string(kShaA) + "'") == kClearTypeHardClearRank);
    assert(queryInt(migrated.get(),
                    "SELECT clear_type FROM scores WHERE chart_sha256='" +
                        std::string(kShaB) + "'") == kClearTypeFullComboRank);
    schemaAfterMigration = schemaSnapshot(migrated.get());
  }

  {
    ScoreRepository reopened(path);
    assert(reopened.EnsureSchema());
  }
  auto idempotent = openDatabase(path);
  assert(queryInt(idempotent.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(schemaSnapshot(idempotent.get()) == schemaAfterMigration);
  assert(queryInt(idempotent.get(),
                  "SELECT COUNT(*) FROM score_sha256_clear_rank_cache WHERE "
                  "chart_sha256='" +
                      std::string(kShaA) + "'") == 0);

  const auto failurePath =
      root / "migration-v7-summary-semantics-failure" / "score.db";
  createVersion6StaleScoreSummaryFixture(failurePath);
  std::string schemaBeforeFailure;
  {
    auto db = openDatabase(failurePath);
    execOrAbort(db.get(),
                "CREATE TRIGGER fail_v7_summary_rebuild BEFORE DELETE ON "
                "score_sha256_clear_rank_cache BEGIN SELECT RAISE(ABORT, "
                "'injected'); END");
    schemaBeforeFailure = schemaSnapshot(db.get());
  }
  ScoreRepository failing(failurePath);
  assert(!failing.EnsureSchema());
  auto failed = openDatabase(failurePath);
  assert(queryInt(failed.get(), "PRAGMA user_version") == 6);
  assert(schemaSnapshot(failed.get()) == schemaBeforeFailure);
  assert(queryInt(failed.get(),
                  "SELECT rank FROM score_sha256_clear_rank_cache WHERE "
                  "chart_sha256='" +
                      std::string(kShaA) + "'") == kClearTypeFullComboRank);
}

void testCourseWritesUseAuthoritativeKeysAndExactMode(
    const std::filesystem::path &root) {
  const auto path = root / "course-write-v6" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  bms_parser::ChartMeta meta = sampleMeta(root, "course-key-authoritative");
  meta.SHA256 = std::string(kShaA);
  meta.MD5 = std::string(kMd5A);
  CoursePlaySession session;
  session.courseId = 71;
  session.courseName = "Renamed course";
  session.constraintJson = "[]";
  session.entries.push_back({.meta = meta});
  session.courseKey = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{{.md5 = std::string(kMd5A)}},
      "[]");
  session.longNoteMode = long_note_mode::kHcnValue;
  const std::string recomputed = course_identity::makeCourseKey(session);
  assert(recomputed != session.courseKey);
  assert(helper.SaveCourseScore(session, sampleState(5, 1), 1, 1));

  auto db = openDatabase(path);
  assert(queryText(db.get(), "SELECT course_key FROM course_scores") ==
         session.courseKey);
  assert(queryInt(db.get(), "SELECT ln_mode FROM course_scores") ==
         long_note_mode::kHcnValue);
  db.reset();

  CoursePlaySession fallback;
  fallback.courseId = 72;
  fallback.courseName = session.courseName;
  fallback.courseGroupName = session.courseGroupName;
  fallback.constraintJson = session.constraintJson;
  fallback.entries = session.entries;
  fallback.longNoteMode = 99;
  assert(helper.SaveCourseScore(fallback, sampleState(4, 1), 1, 1));
  db = openDatabase(path);
  assert(queryText(db.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=72") ==
         recomputed);
  assert(queryInt(db.get(),
                  "SELECT ln_mode FROM course_scores WHERE course_id=72") ==
         long_note_mode::kUnknownValue);

  const auto rejectedPath = root / "course-write-unkeyable" / "score.db";
  CoursePlaySession unkeyable;
  unkeyable.courseId = 73;
  unkeyable.constraintJson = "[]";
  ScoreRepository rejected(rejectedPath);
  assert(!rejected.SaveCourseScore(unkeyable, sampleState(1, 0), 0, 0));
  assert(!std::filesystem::exists(rejectedPath));
}

void testLegacyClassicLongNoteLampFallback() {
  ScoreRankByLongNoteMode ranks;
  ranks.ranks[long_note_mode::kLnValue] = kClearTypeHardClearRank;

  assert(ranks.bestRankForMode(long_note_mode::kCnValue) ==
         kClearTypeHardClearRank);
  assert(ranks.bestRankForMode(long_note_mode::kHcnValue) ==
         kClearTypeHardClearRank);
  assert(ranks.bestRankForMode(long_note_mode::kUnknownValue) ==
         kNoClearTypeRank);

  ranks.ranks[long_note_mode::kCnValue] = kClearTypeEasyClearRank;
  assert(ranks.bestRankForMode(long_note_mode::kCnValue) ==
         kClearTypeEasyClearRank);

  ScoreBestByLongNoteMode bestScores;
  bestScores.snapshots[long_note_mode::kLnValue] =
      ScoreBestSnapshot{.score = 1234};
  assert(!bestScores.bestForMode(long_note_mode::kCnValue).has_value());
}

void testCourseRecallUsesHistoricalScoreAndLamp(const std::filesystem::path &root) {
  const auto path = root / "course-history" / "score.db";
  ScoreRepository scores(path);
  assert(scores.EnsureSchema());
  const auto key = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{{.sha256 = std::string(kShaA)}}, "[]");
  auto db = openDatabase(path);
  insertCourseScoreRow(db.get(), 1, key, "Course", "Group", "[]", 1, 100, 1,
                       kClearTypeHardClearRank, 1);
  insertCourseScoreRow(db.get(), 1, key, "Course", "Group", "[]", 1, 200, 1,
                       kClearTypeNormalClearRank, 1);
  insertCourseScoreRow(db.get(), 1, key, "Course", "Group", "[]", 1, 250, 1,
                       kClearTypeNormalClearRank, 1);
  insertCourseScoreRow(db.get(), 1, key, "Course", "Group", "[]", 1, 300, 1,
                       kClearTypeExHardClearRank, 1);
  execOrAbort(db.get(), "UPDATE course_scores SET created_at='2026-07-14 05:06:07', "
                        "attempt_id=CASE score WHEN 100 THEN 'lamp' WHEN 200 THEN 'best' "
                        "WHEN 250 THEN 'current' ELSE 'future' END");
  result_history_fixture::ResultScene scene{{scores}};
  scene.courseFinal = true;
  scene.local.courseOptions.session = std::make_shared<CoursePlaySession>();
  auto &course = *scene.local.courseOptions.session;
  course.courseKey = key;
  course.courseId = 1;
  course.longNoteMode = 1;
  course.modernCourseAttemptId = "current";
  course.modernCourseResultBrowsing = true;
  scene.loadPreviousBest();
  assert(scene.local.previousBest && scene.local.previousBest->score == 200);
  assert(scene.local.previousLampBest && scene.local.previousLampBest->clearType == kClearTypeHardClearRank);
  course.modernCoursePlayedAtUnixMillis = 1'700'000'000'123LL;
  course.courseReplayData = std::make_shared<CourseReplayData>();
  course.courseReplayData->stages.emplace_back();
  course.courseReplayData->courseKey = key;
  course.courseReplayData->courseId = 1;
  course.courseReplayData->longNoteMode = 1;
  course.courseReplayData->stages.front().replay.resultAttemptId = "current";
  auto &playedMeta = course.courseReplayData->stages.front().replay.chartMeta;
  playedMeta.TotalNotes = 99;
  playedMeta.PlayLength = 111;
  playedMeta.SHA256 = std::string(kShaA);
  playedMeta.Rank = 3;
  course.courseReplayData->completedCharts = 1;
  course.courseReplayData->totalCharts = 3;
  course.courseReplayData->entryFacts = {{100, 123}, {200, 456}, {300, 789}};
  const auto exported = result_presentation::previousBestsForReplayCourse(
      scores, *course.courseReplayData);
  assert(exported.score && exported.score->score == 200);
  assert(exported.lamp && exported.lamp->clearType == kClearTypeHardClearRank);
  course.autoKeySound = true;
  course.replayTouchVisualizationEnabled = false;
  course.replayGhostRenderingEnabled = false;
  scene.startCourseReplay();
  assert(scene.restartedSession && scene.restartedSession->modernCourseAttemptId == "current");
  assert(scene.restartedSession->autoKeySound &&
         scene.restartedSession->replayTouchVisualizationEnabled == false &&
         scene.restartedSession->replayGhostRenderingEnabled == false);
  assert(scene.restartedSession->modernCoursePlayedAtUnixMillis == 1'700'000'000'123LL);
  assert(scene.restartedSession->entries.size() == 3);
  assert(scene.restartedSession->entries[0].meta.TotalNotes == 100 &&
         scene.restartedSession->entries[0].meta.PlayLength == 123 &&
         scene.restartedSession->entries[0].meta.SHA256 == kShaA &&
         scene.restartedSession->entries[0].meta.Rank == 3);
  assert(scene.restartedSession->entries[1].meta.TotalNotes == 200 &&
         scene.restartedSession->entries[1].meta.PlayLength == 456 &&
         scene.restartedSession->entries[2].meta.TotalNotes == 300 &&
         scene.restartedSession->entries[2].meta.PlayLength == 789);
  result_history_fixture::resetCourseForReplayRestart(scene.restartedSession.get());
  assert(scene.restartedSession->modernCourseAttemptId == "current" &&
         scene.restartedSession->modernCoursePlayedAtUnixMillis == 1'700'000'000'123LL);
  scene.restartedSession->courseReplayPlayback = false;
  result_history_fixture::resetCourseForReplayRestart(scene.restartedSession.get());
  assert(scene.restartedSession->modernCourseAttemptId.empty() &&
         scene.restartedSession->modernCoursePlayedAtUnixMillis == 0);
  course.modernCoursePlayedAtUnixMillis = 0;
  // A new live course has an allocated ID before its result exists. It must
  // still compare against the current history, not an unknown past boundary.
  scene.local.previousBestLoaded = false;
  course.modernCourseAttemptId = "new-live-attempt";
  course.modernCourseResultBrowsing = false;
  scene.loadPreviousBest();
  assert(scene.local.previousBest && scene.local.previousBest->score == 300);
}

void testCourseReadsAreKeyAndModeAuthoritative(
    const std::filesystem::path &root) {
  const auto path = root / "course-read-v6" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());
  const std::string keyA = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaA)}},
      "[]");
  const std::string keyB = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaB)}},
      "[]");
  const std::string wildcardKey = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaC)}},
      "[]");
  const std::string missingKey = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaD)}},
      "[]");

  auto db = openDatabase(path);
  insertCourseScoreRow(db.get(), 11, keyA, "Old name", "Group", "[]", 1, 200, 1,
                       kClearTypeEasyClearRank, long_note_mode::kCnValue);
  insertCourseScoreRow(db.get(), 44, keyA, "Old name", "Group", "[]", 1, 150, 1,
                       kClearTypeNormalClearRank, long_note_mode::kLnValue);
  insertCourseScoreRow(db.get(), 55, keyA, "Old name", "Group", "[]", 1, 900, 1,
                       kClearTypeHardClearRank, long_note_mode::kHcnValue);
  insertCourseScoreRow(db.get(), 11, keyB, "Other content", "Group", "[]", 1,
                       999, 1, kClearTypeFullComboRank,
                       long_note_mode::kCnValue);
  insertCourseScoreRow(db.get(), 66, "", "Blank legacy", "Group", "[]", 1, 300,
                       1, kClearTypeNormalClearRank, long_note_mode::kCnValue);
  insertCourseScoreRow(db.get(), 67, "", "Other blank legacy", "Group", "[]", 1,
                       800, 1, kClearTypeHardClearRank,
                       long_note_mode::kCnValue);
  insertCourseScoreRow(db.get(), 77, "malformed", "Malformed", "Group", "[]", 1,
                       1000, 1, kClearTypeFullComboRank,
                       long_note_mode::kCnValue);
  insertCourseScoreRow(db.get(), 88, wildcardKey, "Wildcard", "Group", "[]", 1,
                       500, 1, kClearTypeNormalClearRank, -1);
  insertCourseScoreRow(db.get(), 88, wildcardKey, "Wildcard", "Group", "[]", 1,
                       400, 1, kClearTypeHardClearRank,
                       long_note_mode::kCnValue);
  db.reset();

  CoursePlaySession renamed;
  renamed.courseId = 999;
  renamed.courseKey = keyA;
  renamed.courseName = "New name";
  renamed.longNoteMode = long_note_mode::kCnValue;
  const auto byKey = helper.LoadBestCourseScore(renamed);
  assert(byKey.has_value() && byKey->score == 200);

  const auto lookupSession = [&](int courseId, std::string courseKey) {
    CoursePlaySession lookup;
    lookup.courseId = courseId;
    lookup.courseKey = std::move(courseKey);
    lookup.courseName = renamed.courseName;
    lookup.longNoteMode = renamed.longNoteMode;
    return lookup;
  };

  CoursePlaySession mismatchingKey = lookupSession(11, missingKey);
  assert(!helper.LoadBestCourseScore(mismatchingKey).has_value());

  CoursePlaySession blankFallback = lookupSession(66, missingKey);
  const auto byBlankId = helper.LoadBestCourseScore(blankFallback);
  assert(byBlankId.has_value() && byBlankId->score == 300);

  CoursePlaySession emptyRequestedKey;
  emptyRequestedKey.courseId = 66;
  emptyRequestedKey.longNoteMode = long_note_mode::kCnValue;
  const auto blankRequestById = helper.LoadBestCourseScore(emptyRequestedKey);
  assert(blankRequestById.has_value() && blankRequestById->score == 300);

  CoursePlaySession malformedDoesNotFallback = lookupSession(77, missingKey);
  assert(!helper.LoadBestCourseScore(malformedDoesNotFallback).has_value());

  CoursePlaySession wildcard = lookupSession(88, wildcardKey);
  for (int mode : long_note_mode::kPlayableValues) {
    wildcard.longNoteMode = mode;
    const auto score = helper.LoadBestCourseScore(wildcard);
    assert(score.has_value() && score->score == 500);
  }

  db = openDatabase(path);
  insertCourseScoreRow(db.get(), 88, wildcardKey, "Wildcard", "Group", "[]", 1,
                       600, 1, kClearTypeEasyClearRank,
                       long_note_mode::kCnValue);
  db.reset();
  wildcard.longNoteMode = long_note_mode::kCnValue;
  const auto exactHigher = helper.LoadBestCourseScore(wildcard);
  assert(exactHigher.has_value() && exactHigher->score == 600);
}

void testCourseLampCacheSeparatesKeysIdsAndModes(
    const std::filesystem::path &root) {
  const auto path = root / "course-lamp-v6" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());
  const std::string keyA = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaA)}},
      "[]");
  const std::string keyB = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaB)}},
      "[]");

  auto db = openDatabase(path);
  insertCourseScoreRow(db.get(), 1, keyA, "Old", "Group", "[]", 1, 100, 1,
                       kClearTypeEasyClearRank, long_note_mode::kLnValue);
  insertCourseScoreRow(db.get(), 2, keyA, "New", "Group", "[]", 1, 200, 1,
                       kClearTypeHardClearRank, long_note_mode::kCnValue);
  insertCourseScoreRow(db.get(), 3, keyA, "Wildcard", "Group", "[]", 1, 150, 1,
                       kClearTypeNormalClearRank, -1);
  insertCourseScoreRow(db.get(), 50, keyB, "Nonblank", "Group", "[]", 1, 300, 1,
                       kClearTypeFullComboRank, long_note_mode::kLnValue);
  insertCourseScoreRow(db.get(), 50, "", "Blank", "Group", "[]", 1, 90, 1,
                       kClearTypeAssistedEasyClearRank,
                       long_note_mode::kLnValue);
  db.reset();

  const ScoreClearRankCache cache = helper.LoadBestClearRanks();
  assert(cache.bestCourseRankFor(keyA, 999, long_note_mode::kLnValue) ==
         kClearTypeNormalClearRank);
  assert(cache.bestCourseRankFor(keyA, 999, long_note_mode::kCnValue) ==
         kClearTypeHardClearRank);
  assert(cache.bestCourseRankFor(keyA, 999, long_note_mode::kHcnValue) ==
         kClearTypeNormalClearRank);
  assert(cache.bestCourseRankFor("missing", 50, long_note_mode::kLnValue) ==
         kClearTypeAssistedEasyClearRank);
  assert(cache.bestCourseRankFor("missing", 2, long_note_mode::kCnValue) ==
         kNoClearTypeRank);
}

std::vector<course_identity::ChartIdentity> enrichedRecoveryCharts() {
  return {{.sha256 = std::string(kShaA), .md5 = std::string(kMd5A)},
          {.sha256 = std::string(kShaB), .md5 = std::string(kMd5B)}};
}

void testCourseRecoveryUsesStrongestCommonEvidenceAndOwnsResult(
    const std::filesystem::path &root) {
  const auto path = root / "course-recovery-v6" / "score.db";
  createVersion5CourseMigrationFixture(path);
  {
    auto db = openDatabase(path);
    const std::vector<course_identity::ChartIdentity> md5Charts = {
        {.md5 = std::string(kMd5A)}, {.md5 = std::string(kMd5B)}};
    insertCourseScoreRow(db.get(), 17,
                         legacyCourseKey("Legacy Course", "[]", md5Charts),
                         "Legacy Course", "Legacy Group", "[]", 2, 2000, 2,
                         kClearTypeEasyClearRank);
  }

  const auto enriched = enrichedRecoveryCharts();
  const std::string currentKey = course_identity::makeCourseKey(enriched, "[]");
  std::vector<course_identity::Definition> definitions = {
      {.courseId = 700,
       .courseKey = currentKey,
       .name = "Current renamed course",
       .groupName = "Current group",
       .constraintJson = "[]",
       .charts = enriched},
      {.courseId = 701,
       .courseKey = currentKey,
       .name = "Duplicate current definition",
       .groupName = "Other group",
       .constraintJson = "[]",
       .charts = enriched},
  };

  ScoreRepository helper(path);
  const CourseScoreRecoveryResult result =
      helper.RecoverCourseRecords(definitions);
  assert(result.ok());
  assert(result.evidence.size() == 1);
  assert((result.evidence.front() ==
          CourseScoreEvidence{.legacyCourseId = 17,
                              .totalCharts = 2,
                              .courseName = "Legacy Course",
                              .courseGroupName = "Legacy Group",
                              .canonicalConstraintPayload = "[]",
                              .courseKey = currentKey}));
  definitions.clear();
  assert(result.evidence.front().courseKey == currentKey);

  auto db = openDatabase(path);
  assert(queryText(db.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=17 "
                   "ORDER BY id LIMIT 1") == currentKey);
  assert(queryText(db.get(),
                   "SELECT legacy_course_key FROM course_scores WHERE "
                   "course_id=17 ORDER BY id LIMIT 1")
             .starts_with("course:Legacy Course\n"));
  assert(queryText(db.get(),
                   "SELECT course_id || '|' || course_name || '|' || "
                   "course_group_name || '|' || constraint_json || '|' || "
                   "total_charts FROM course_scores WHERE course_id=17 "
                   "ORDER BY id LIMIT 1") ==
         "17|Legacy Course|Legacy Group|[]|2");
}

void testCourseRecoveryFailsClosedOnAmbiguityAndFailure(
    const std::filesystem::path &root) {
  const auto path = root / "course-recovery-ambiguous" / "score.db";
  createVersion5CourseMigrationFixture(path);
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  const std::vector<course_identity::ChartIdentity> firstCharts = {
      {.sha256 = std::string(kShaA), .md5 = std::string(kMd5A)},
      {.sha256 = std::string(kShaB), .md5 = std::string(kMd5B)}};
  const std::vector<course_identity::ChartIdentity> secondCharts = {
      {.sha256 = std::string(kShaC), .md5 = std::string(kMd5A)},
      {.sha256 = std::string(kShaD), .md5 = std::string(kMd5B)}};
  const std::string firstKey =
      course_identity::makeCourseKey(firstCharts, "[]");
  const std::string secondKey =
      course_identity::makeCourseKey(secondCharts, "[]");
  const std::vector<course_identity::Definition> definitions = {
      {.courseId = 801,
       .courseKey = firstKey,
       .constraintJson = "[]",
       .charts = firstCharts},
      {.courseId = 802,
       .courseKey = secondKey,
       .constraintJson = "[]",
       .charts = secondCharts},
  };

  auto db = openDatabase(path);
  insertCourseScoreRow(db.get(), 99, firstKey, "Shared tuple", "Old group",
                       "[]", 2, 100, 1, kClearTypeEasyClearRank,
                       long_note_mode::kLnValue);
  insertCourseScoreRow(db.get(), 99, secondKey, "Shared tuple", "Old group",
                       "[]", 2, 110, 1, kClearTypeNormalClearRank,
                       long_note_mode::kLnValue);
  db.reset();

  const CourseScoreRecoveryResult ambiguous =
      helper.RecoverCourseRecords(definitions);
  assert(ambiguous.ok());
  db = openDatabase(path);
  const std::vector<course_identity::ChartIdentity> md5Charts = {
      {.md5 = std::string(kMd5A)}, {.md5 = std::string(kMd5B)}};
  assert(queryText(db.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=17") ==
         course_identity::makeCourseKey(md5Charts, "[]"));
  assert(queryText(db.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=19") ==
         "not-a-course-key");
  assert(queryText(db.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=20")
             .empty());
  const auto sharedEvidence = std::ranges::count_if(
      ambiguous.evidence, [](const CourseScoreEvidence &item) {
        return item.legacyCourseId == 99 && item.courseName == "Shared tuple";
      });
  assert(sharedEvidence == 2);
  db.reset();

  const auto failurePath = root / "course-recovery-failure" / "score.db";
  createVersion5CourseMigrationFixture(failurePath);
  ScoreRepository failing(failurePath);
  assert(failing.EnsureSchema());
  {
    auto failureDb = openDatabase(failurePath);
    execOrAbort(failureDb.get(),
                "CREATE TRIGGER fail_recovery_update BEFORE UPDATE OF "
                "course_key ON course_scores BEGIN SELECT RAISE(ABORT, "
                "'injected recovery failure'); END");
  }
  const std::uint64_t revisionBefore = failing.GetRevision();
  const CourseScoreRecoveryResult failed = failing.RecoverCourseRecords(
      std::vector<course_identity::Definition>{{.courseId = 900,
                                                .courseKey = firstKey,
                                                .constraintJson = "[]",
                                                .charts = firstCharts}});
  assert(!failed.ok());
  assert(failed.evidence.empty());
  assert(failing.GetRevision() == revisionBefore);
  auto failureDb = openDatabase(failurePath);
  assert(queryText(failureDb.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=17") ==
         course_identity::makeCourseKey(md5Charts, "[]"));
}

void testIgnoredRecoveryUpdateDoesNotAdvanceRevision(
    const std::filesystem::path &root) {
  const auto path = root / "course-recovery-ignored-update" / "score.db";
  createVersion5CourseMigrationFixture(path);
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  auto db = openDatabase(path);
  execOrAbort(db.get(),
              "CREATE TRIGGER ignore_recovery_update BEFORE UPDATE OF "
              "course_key ON course_scores BEGIN SELECT RAISE(IGNORE); END");
  db.reset();

  const auto charts = enrichedRecoveryCharts();
  const std::string currentKey = course_identity::makeCourseKey(charts, "[]");
  const std::uint64_t revisionBefore = helper.GetRevision();
  const CourseScoreRecoveryResult result = helper.RecoverCourseRecords(
      std::vector<course_identity::Definition>{{.courseId = 901,
                                                .courseKey = currentKey,
                                                .constraintJson = "[]",
                                                .charts = charts}});
  assert(result.ok());
  assert(helper.GetRevision() == revisionBefore);

  db = openDatabase(path);
  const std::vector<course_identity::ChartIdentity> md5Charts = {
      {.md5 = std::string(kMd5A)}, {.md5 = std::string(kMd5B)}};
  assert(queryText(db.get(),
                   "SELECT course_key FROM course_scores WHERE course_id=17") ==
         course_identity::makeCourseKey(md5Charts, "[]"));
}

void testFutureVersionIsRejected(const std::filesystem::path &root) {
  const auto path = root / "future-score-recovery" / "score.db";
  createFutureSentinelDatabase(path);
  {
    auto db = openDatabase(path);
    execOrAbort(db.get(), "PRAGMA user_version=" +
                              std::to_string(
                                  ScoreRepository::kCurrentSchemaVersion + 1));
  }
  const auto before = rawDatabaseFamilySnapshot(path);
  ScoreRepository helper(path);
  assert(!helper.EnsureSchema());
  CoursePlaySession session;
  session.courseId = 7;
  session.courseKey = course_identity::makeCourseKey(
      std::vector<course_identity::ChartIdentity>{
          {.sha256 = std::string(kShaA)}},
      "[]");
  session.entries.push_back({.meta = sampleMeta(root, "future-score")});
  assert(!helper.SaveCourseScore(session, sampleState(1, 0), 1, 1));
  const CourseScoreRecoveryResult result = helper.RecoverCourseRecords({});
  assert(!result.ok());
  assert(result.evidence.empty());
  assert(rawDatabaseFamilySnapshot(path) == before);
}

void testChartAndCourseRoundTripAndPathIsolation(
    const std::filesystem::path &root) {
  const auto firstPath = root / "profiles" / "one" / "score.db";
  const auto secondPath = root / "profiles" / "two" / "score.db";
  ScoreRepository first(firstPath);
  ScoreRepository second(secondPath);
  assert(first.EnsureSchema());
  assert(second.EnsureSchema());

  const auto meta = sampleMeta(root, "roundtrip");
  const auto state = sampleState(20, 5);
  const auto provenance = sampleProvenance("roundtrip");
  assert(first.SaveScore(meta, state, provenance));

  CoursePlaySession session;
  session.courseId = 23;
  session.courseName = "Course";
  session.courseGroupName = "Group";
  session.constraintJson = "{}";
  session.entries.push_back({.meta = meta});
  assert(first.SaveCourseScore(session, state, 1, 1, provenance));

  auto firstDb = openDatabase(firstPath);
  assert(queryInt(firstDb.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(firstDb.get(), "SELECT COUNT(*) FROM course_scores") == 1);
  assert(readStoredProvenance(firstDb.get(), "scores", 1) == provenance);
  assert(readStoredProvenance(firstDb.get(), "course_scores", 1) == provenance);
  for (const std::string table : {"scores", "course_scores"}) {
    assert(queryInt(firstDb.get(),
                    "SELECT ruleset_version FROM " + table + " WHERE id=1") ==
           RulesetDescriptor::kCurrentVersion);
    assert(queryInt(firstDb.get(),
                    "SELECT eligibility FROM " + table + " WHERE id=1") ==
           static_cast<int>(ScoreEligibility::Verified));
  }

  auto secondDb = openDatabase(secondPath);
  assert(queryInt(secondDb.get(), "SELECT COUNT(*) FROM scores") == 0);
  assert(queryInt(secondDb.get(), "SELECT COUNT(*) FROM course_scores") == 0);

  ScoreRepository retargetable;
  const std::uint64_t revisionBefore = retargetable.GetRevision();
  retargetable.SetDatabasePath(firstPath);
  assert(retargetable.GetDatabasePath() == firstPath);
  assert(retargetable.GetRevision() > revisionBefore);
}

void testCourseSelectorOptionScoresMatchBeatorajaBuckets(
    const std::filesystem::path &root) {
  const auto path = root / "course-selector-option-scores" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  CoursePlaySession session;
  session.courseId = 24;
  session.courseName = "Selector Course";
  session.courseGroupName = "Group";
  session.constraintJson = "[]";
  session.longNoteMode = 2;
  session.entries.push_back({.meta = sampleMeta(root, "selector-course")});
  session.courseKey = course_identity::makeCourseKey(session);

  const auto save = [&](std::string player1, std::string player2, bool flip,
                        std::string provenanceName) {
    ScoreProvenance provenance = sampleProvenance(provenanceName);
    provenance.player1.option = std::move(player1);
    provenance.player2.option = std::move(player2);
    provenance.doublePlayFlip = flip;
    assert(helper.SaveCourseScore(session, sampleState(20, 5), 1, 1,
                                  provenance));
  };
  save("NORMAL", "NORMAL", false, "selector-normal");
  save("MIRROR", "MIRROR", true, "selector-mirror");
  save("RANDOM", "NORMAL", false, "selector-random-score");
  save("NORMAL", "RANDOM", false, "selector-random-lamp");

  {
    auto db = openDatabase(path);
    execOrAbort(
        db.get(),
        "UPDATE course_scores SET score=100,max_score=200,bad=6,poor=2,"
        "kpoor=1,clear_type=" +
            std::to_string(kClearTypeNormalClearRank) + " WHERE id=1;" +
            "UPDATE course_scores SET score=110,max_score=220,bad=3,poor=1,"
            "kpoor=0,clear_type=" +
            std::to_string(kClearTypeHardClearRank) + " WHERE id=2;" +
            "UPDATE course_scores SET score=180,max_score=200,bad=7,poor=2,"
            "kpoor=1,clear_type=" +
            std::to_string(kClearTypeEasyClearRank) + " WHERE id=3;" +
            "UPDATE course_scores SET score=160,max_score=240,bad=1,poor=1,"
            "kpoor=0,clear_type=" +
            std::to_string(kClearTypeFullComboRank) + " WHERE id=4");
  }

  const auto scores = helper.LoadCourseSelectorOptionScores(
      session.courseKey, session.courseId, session.longNoteMode, true);
  assert(scores[0].has_value());
  assert(scores[0]->score == 100);
  assert(scores[0]->maxScore == 200);
  assert(scores[0]->badPoints == 9);
  assert(scores[0]->clearType == kClearTypeNormalClearRank);
  assert(scores[1].has_value());
  assert(scores[1]->score == 110);
  assert(scores[1]->maxScore == 220);
  assert(scores[1]->badPoints == 4);
  assert(scores[1]->clearType == kClearTypeHardClearRank);
  assert(scores[2].has_value());
  assert(scores[2]->score == 180);
  assert(scores[2]->maxScore == 240);
  assert(scores[2]->badPoints == 2);
  assert(scores[2]->clearType == kClearTypeFullComboRank);
}

void testModifiedPlaybackDoesNotUpdateBestScores(
    const std::filesystem::path &root) {
  const auto path = root / "assisted-clear-cap" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  const auto meta = sampleMeta(root, "assisted-clear-cap");
  RhythmState state = sampleState(meta.TotalNotes, 0);
  state.comboBreak = 0;
  state.maxCombo = meta.TotalNotes;
  state.currentGauge = 100.0f;
  state.setAssistClearMark(true);

  ScoreProvenance provenance = sampleProvenance("assisted-clear-cap");
  provenance.playback = {.percent = 75,
                         .mode = audio::PlaybackMode::PitchShift};
  provenance.eligibility = ScoreEligibility::Modified;
  assert(helper.SaveScore(meta, state, provenance));

  CoursePlaySession session;
  session.courseId = 91;
  session.courseName = "Assisted Course";
  session.constraintJson = "{}";
  session.longNoteMode = meta.LnMode;
  session.entries.push_back({.meta = meta});
  session.courseKey = course_identity::makeCourseKey(session);
  assert(helper.SaveCourseScore(session, state, 1, 1, provenance));

  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT clear_type FROM scores") ==
         kClearTypeLightAssistedEasyClearRank);
  assert(queryInt(db.get(), "SELECT clear_type FROM course_scores") ==
         kClearTypeLightAssistedEasyClearRank);
  db.reset();

  const ScoreClearRankCache cache = helper.LoadBestClearRanks();
  assert(cache.bestRankFor(meta) == kClearTypeLightAssistedEasyClearRank);
  assert(cache.bestCourseRankFor(session.courseKey, session.courseId,
                                 meta.LnMode) == kClearTypeLightAssistedEasyClearRank);
  assert(!helper.LoadBestScore(meta).has_value());
  assert(!helper.LoadBestCourseScore(session).has_value());
}

void testVersion14CourseBadPointsMigration(const std::filesystem::path &root) {
  const auto path = root / "course-bp-migration" / "score.db";
  createVersion4ScoreFixture(path);
  {
    ScoreRepository repository(path);
    repository.SetChartDatabasePath(scannedEmptyLibrary(root));
    assert(repository.EnsureSchema());
  }
  auto db = openDatabase(path);
  assert(columnExists(db.get(), "course_scores", "bad_points"));
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores "
                           "WHERE bad_points IS NULL") == 1);
  const auto outcome = courseOutcome(db.get());
  const auto provenance = queryText(db.get(),
      "SELECT provenance_json FROM course_scores WHERE id=1");
  execOrAbort(db.get(), "ALTER TABLE course_scores DROP COLUMN bad_points");
  execOrAbort(db.get(), "PRAGMA user_version=13");
  const auto denyAlter = [](void *, int action, const char *, const char *table,
                            const char *, const char *) {
    return action == SQLITE_ALTER_TABLE && table &&
                   std::string_view(table) == "course_scores"
               ? SQLITE_DENY : SQLITE_OK;
  };
  assert(sqlite3_set_authorizer(db.get(), denyAlter, nullptr) == SQLITE_OK);
  assert(!score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(sqlite3_set_authorizer(db.get(), nullptr, nullptr) == SQLITE_OK);
  assert(queryInt(db.get(), "PRAGMA user_version") == 13);
  assert(!columnExists(db.get(), "course_scores", "bad_points"));
  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(queryInt(db.get(), "PRAGMA user_version") == ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores "
                           "WHERE bad_points IS NULL") == 1);
  assert(courseOutcome(db.get()) == outcome);
  assert(queryText(db.get(), "SELECT provenance_json FROM course_scores "
                            "WHERE id=1") == provenance);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores "
                           "WHERE result_fingerprint IS NULL") == 1);
  assert(score_repository_detail::CurrentSchemaIsValid(db.get()));
  const auto schema = schemaSnapshot(db.get());
  assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
  assert(schemaSnapshot(db.get()) == schema);
}

void testCurrentCourseBadPointsSchemaFailsClosed(const std::filesystem::path &root) {
  const std::array definitions{"", "TEXT", "INTEGER DEFAULT 0",
                               "INTEGER NOT NULL DEFAULT 0"};
  for (std::size_t index = 0; index < definitions.size(); ++index) {
    const auto path = root / ("course-bp-shape-" + std::to_string(index)) / "score.db";
    {
      ScoreRepository repository(path);
      assert(repository.EnsureSchema());
    }
    auto db = openDatabase(path);
    execOrAbort(db.get(), "ALTER TABLE course_scores DROP COLUMN bad_points");
    if (std::string_view(definitions[index]).size() != 0) {
      execOrAbort(db.get(), "ALTER TABLE course_scores ADD COLUMN bad_points " +
                               std::string(definitions[index]));
    }
    const auto schema = schemaSnapshot(db.get());
    assert(!score_repository_detail::CurrentSchemaIsValid(db.get()));
    assert(!score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
    assert(schemaSnapshot(db.get()) == schema);
  }
}

void testParityUpdateKeepsPreviousBestScores(const std::filesystem::path &root) {
  for (const auto selection : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    const auto current = RulesetDescriptor::For(selection);
    const auto name = "parity-update-best-" + current.id;
    const auto path = root / name / "score.db";
    const auto meta = sampleMeta(root, name);
    auto previous = sampleProvenance(name);
    previous.ruleset = current;
    previous.ruleset.version = selection == GameplayRuleset::LR2 ? 4 : 3;
    previous.stages.front().candidateSelection =
        selection == GameplayRuleset::LR2 ? gameplay::CandidateSelectionMode::Combo
                                         : gameplay::CandidateSelectionMode::Lowest;
    CoursePlaySession session;
    session.courseId = 94;
    session.courseName = name;
    session.constraintJson = "{}";
    session.longNoteMode = meta.LnMode;
    session.entries.push_back({.meta = meta});
    session.courseKey = course_identity::makeCourseKey(session);
    ScoreRepository initial(path);
    auto historicalState = sampleState(30, 5);
    historicalState.gaugeType = GaugeType::Hard;
    assert(initial.SaveScore(meta, historicalState, previous));
    assert(initial.SaveCourseScore(session, historicalState, 1, 1, previous));
    // A lower current score must not displace the grandfathered best.
    auto fresh = previous;
    fresh.ruleset = current;
    assert(initial.SaveScore(meta, sampleState(20, 5), fresh));
    // Higher scores outside this exact transition must still be excluded.
    for (int variant = 0; variant < 6; ++variant) {
      auto excluded = previous;
      if (variant == 0) --excluded.ruleset.version;
      if (variant == 1) excluded.ruleset.version = current.version + 1;
      if (variant == 2) excluded.ruleset.scoringModel = "custom-scoring";
      if (variant == 3) excluded.ruleset.judgementModel = "custom-judgement";
      if (variant == 4) excluded.ruleset.gaugeModel = "custom-gauge";
      if (variant == 5) {
        excluded.autoPlay = true;
        excluded.eligibility = ScoreEligibility::Modified;
      }
      auto excludedState = sampleState(50, 5);
      excludedState.gaugeType = GaugeType::ExHard;
      assert(initial.SaveScore(meta, excludedState, excluded));
      assert(initial.SaveCourseScore(session, excludedState, 1, 1, excluded));
    }
    initial.Shutdown();

    std::string chartEvidence, courseEvidence;
    {
      auto db = openDatabase(path);
      chartEvidence = queryText(db.get(),
          "SELECT provenance_json FROM scores WHERE id=1");
      courseEvidence = queryText(db.get(),
          "SELECT provenance_json FROM course_scores WHERE id=1");
      // Reproduce the shipped v14 cache policy, including a populated cache
      // that the empty-cache repair path cannot restore.
      std::vector<std::string> indexes;
      SqliteStatementHandle stmt;
      assert(prepareSqliteStatement(db.get(), "SELECT name FROM sqlite_master "
          "WHERE name LIKE 'idx_scores_best_eligible_%'", stmt) == SQLITE_OK);
      while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
        indexes.push_back(sqliteColumnString(stmt.get(), 0));
      }
      stmt.reset();
      for (const auto &index : indexes) {
        execOrAbort(db.get(), "DROP INDEX " + index);
      }
      execOrAbort(db.get(), "CREATE INDEX idx_scores_best_eligible_5_4 "
          "ON scores(chart_sha256) WHERE ruleset_version=5");
      execOrAbort(db.get(), "UPDATE score_sha256_best_score_cache "
          "SET score_id=2,score=45");
      execOrAbort(db.get(), "UPDATE score_sha256_clear_rank_cache SET rank=" +
          std::to_string(kClearTypeNormalClearRank));
    }
    if (selection == GameplayRuleset::Beatoraja) {
      // Menu queries can encounter the profile first via an attached database.
      auto charts = openDatabase(root / name / "chart.db");
      assert(!score_cache_queries::prepareScoreQueryDatabase(charts.get(), path));
      assert(queryInt(charts.get(), "SELECT score FROM "
          "score_db.score_sha256_best_score_cache") == 65);
    }
    ScoreRepository reopened(path);
    assert(reopened.EnsureSchema());
    const auto best = reopened.LoadBestScore(meta, std::nullopt, std::nullopt, 2);
    assert(best && best->score == 65);
    const auto filtered = reopened.LoadBestScoreForRuleset(meta, current, 2);
    assert(filtered && filtered->score == 65);
    const auto course = reopened.LoadBestCourseScore(session);
    assert(course && course->score == 65);
    const auto cached = reopened.LoadBestScores().bestForHash(meta.SHA256, 2);
    assert(cached && cached->score == 65);
    const auto ranks = reopened.LoadBestClearRanks();
    assert(ranks.bestRankFor(meta) == kClearTypeHardClearRank);
    assert(ranks.bestCourseRankFor(session.courseKey, session.courseId, 2) ==
           kClearTypeHardClearRank);
    const auto lamp = reopened.LoadBestClearScore(
        meta, std::nullopt, std::nullopt, 2);
    assert(lamp && lamp->score == 65 && lamp->clearType == kClearTypeHardClearRank);
    const auto other = RulesetDescriptor::For(selection == GameplayRuleset::LR2
        ? GameplayRuleset::Beatoraja : GameplayRuleset::LR2);
    assert(!reopened.LoadBestScoreForRuleset(meta, other, 2));
    auto future = current;
    ++future.version;
    assert(!reopened.LoadBestScoreForRuleset(meta, future, 2));
    reopened.Shutdown();
    auto db = openDatabase(path);
    assert(queryText(db.get(), "SELECT provenance_json FROM scores WHERE id=1") ==
           chartEvidence);
    assert(queryText(db.get(),
        "SELECT provenance_json FROM course_scores WHERE id=1") == courseEvidence);
    SqliteInitializationTrace trace(db.get());
    assert(score_repository_detail::EnsureSchemaOnConnection(db.get(), {}));
    assert(!trace.contains("DELETE FROM score_sha256_best_score_cache"));
  }
}

void testPreviousRulesetScoresRemainHistoryButNotBest(
    const std::filesystem::path &root) {
  const auto path = root / "previous-ruleset-best" / "score.db";
  ScoreRepository initial(path);
  assert(initial.EnsureSchema());
  const auto meta = sampleMeta(root, "previous-ruleset-best");
  const auto state = sampleState(20, 5);
  const auto provenance = sampleProvenance("previous-ruleset-best");
  assert(initial.SaveScore(meta, state, provenance));
  CoursePlaySession session;
  session.courseId = 93;
  session.courseName = "Previous ruleset course";
  session.constraintJson = "{}";
  session.longNoteMode = meta.LnMode;
  session.entries.push_back({.meta = meta});
  session.courseKey = course_identity::makeCourseKey(session);
  assert(initial.SaveCourseScore(session, state, 1, 1, provenance));
  assert(initial.LoadBestScore(meta).has_value());
  initial.Shutdown();

  std::string savedProvenance;
  {
    auto db = openDatabase(path);
    // Model a persisted, populated v13 database from the old LR2 revision.
    for (const std::string table : {"scores", "course_scores"}) {
      execOrAbort(db.get(), "UPDATE " + table +
          " SET ruleset_version=3, provenance_json=json_set(provenance_json, "
          "'$.ruleset.version', 3)");
    }
    savedProvenance = serializeScoreProvenance(
        readStoredProvenance(db.get(), "scores", 1));
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM "
                             "score_sha256_best_score_cache") == 1);
    execOrAbort(db.get(), "PRAGMA user_version=13");
  }

  ScoreRepository migrated(path);
  assert(migrated.EnsureSchema());
  assert(!migrated.LoadBestScore(meta).has_value());
  assert(!migrated.LoadBestCourseScore(session).has_value());
  const auto ranks = migrated.LoadBestClearRanks();
  assert(ranks.bestRankFor(meta) == kNoClearTypeRank);
  assert(ranks.bestCourseRankFor(session.courseKey, session.courseId,
                                meta.LnMode) == kNoClearTypeRank);
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM "
                           "score_sha256_best_score_cache") == 0);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM "
                           "score_sha256_clear_rank_cache") == 0);
  assert(serializeScoreProvenance(readStoredProvenance(db.get(), "scores", 1)) ==
         savedProvenance);
}

void testVersion8MigrationReclassifiesBeatorajaValidScores(
    const std::filesystem::path &root) {
  const auto path = root / "migration-v8-beatoraja-eligibility" / "score.db";
  ScoreRepository initial(path);
  assert(initial.EnsureSchema());

  const auto meta = sampleMeta(root, "migration-v8-beatoraja-eligibility");
  const auto state = sampleState(20, 5);

  ScoreProvenance chartProvenance = sampleProvenance("migration-v8-chart");
  chartProvenance.ruleset =
      RulesetDescriptor::For(GameplayRuleset::Beatoraja);
  chartProvenance.stages.front().candidateSelection =
      gameplay::CandidateSelectionMode::Lowest;
  chartProvenance.gaugeAutoShift = GaugeAutoShiftMode::SurvivalToGroove;
  chartProvenance.gaugeAutoShiftLowerBound = GaugeType::Hard;
  chartProvenance.eligibility = ScoreEligibility::Modified;
  assert(initial.SaveScore(meta, state, chartProvenance));

  CoursePlaySession session;
  session.courseId = 92;
  session.courseName = "Beatoraja-valid course";
  session.constraintJson = "{}";
  session.longNoteMode = meta.LnMode;
  session.entries.push_back({.meta = meta});
  session.courseKey = course_identity::makeCourseKey(session);

  ScoreProvenance courseProvenance = sampleProvenance("migration-v8-course");
  courseProvenance.ruleset =
      RulesetDescriptor::For(GameplayRuleset::Beatoraja);
  courseProvenance.stages.front().candidateSelection =
      gameplay::CandidateSelectionMode::Lowest;
  courseProvenance.gaugeProfile = GaugeProfile::CourseDefault;
  courseProvenance.gaugeAutoShift = GaugeAutoShiftMode::Continue;
  courseProvenance.stages.front().judgeRankSource =
      JudgeRankSource::CourseConstraint;
  courseProvenance.eligibility = ScoreEligibility::Modified;
  assert(initial.SaveCourseScore(session, state, 1, 1, courseProvenance));

  assert(!initial.LoadBestScore(meta).has_value());
  assert(!initial.LoadBestCourseScore(session).has_value());
  initial.Shutdown();

  {
    auto db = openDatabase(path);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores") == 1);
    removeAttemptIdentityFromCurrentSchema(db.get());
    execOrAbort(db.get(), "PRAGMA user_version = 7");
  }

  ScoreRepository migrated(path);
  migrated.SetChartDatabasePath(scannedEmptyLibrary(root));
  assert(migrated.EnsureSchema());
  assert(migrated.LoadBestScore(meta).has_value());
  assert(migrated.LoadBestCourseScore(session).has_value());

  auto db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  for (const std::string table : {"scores", "course_scores"}) {
    assert(queryInt(db.get(),
                    "SELECT eligibility FROM " + table + " WHERE id=1") ==
           static_cast<int>(ScoreEligibility::Verified));
    assert(readStoredProvenance(db.get(), table, 1).eligibility ==
           ScoreEligibility::Verified);
  }
}

void testFutureVersionRejectsWithoutSchemaMutation(
    const std::filesystem::path &root) {
  const auto path = root / "future" / "score.db";
  auto db = openDatabase(path);
  execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT)");
  execOrAbort(db.get(), "INSERT INTO sentinel VALUES ('unchanged')");
  execOrAbort(db.get(), "PRAGMA user_version = 99");
  const std::string before = schemaSnapshot(db.get());
  db.reset();

  ScoreRepository helper(path);
  assert(!helper.EnsureSchema());

  auto after = openDatabase(path);
  assert(queryInt(after.get(), "PRAGMA user_version") == 99);
  assert(schemaSnapshot(after.get()) == before);
  assert(queryText(after.get(), "SELECT value FROM sentinel") == "unchanged");
  assert(!tableExists(after.get(), "scores"));
  assert(!tableExists(after.get(), "course_scores"));
}

void testLegacyPublicWriteEntryPointsEnsureUnifiedSchema(
    const std::filesystem::path &root) {
  const auto path = root / "legacy-public-api" / "score.db";
  ScoreRepository helper(path);

  const auto meta = sampleMeta(root, "legacy-public-api");
  const auto state = sampleState(12, 3);
  CoursePlaySession session;
  session.courseId = 51;
  session.courseName = "Legacy public API course";
  session.entries.push_back({.meta = meta});

  assert(helper.SaveScore(meta, state));
  assert(helper.SaveCourseScore(session, state, 1, 1));
  auto db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") ==
         ScoreRepository::kCurrentSchemaVersion);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 1);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores") == 1);
}

void testFutureVersionRejectsDirectScoreWrites(
    const std::filesystem::path &root) {
  const auto path = root / "future-direct-write" / "score.db";
  {
    ScoreRepository bootstrap(path);
    assert(bootstrap.EnsureSchema());
  }

  auto db = openDatabase(path);
  execOrAbort(db.get(), "PRAGMA user_version = 99");
  const std::string schemaBefore = schemaSnapshot(db.get());
  db.reset();

  const auto meta = sampleMeta(root, "future-direct-write");
  const auto state = sampleState(9, 1);
  CoursePlaySession session;
  session.courseId = 52;
  session.courseName = "Future direct write course";
  session.entries.push_back({.meta = meta});

  ScoreRepository helper(path);
  assert(!helper.SaveScore(meta, state));
  assert(!helper.SaveCourseScore(session, state, 1, 1));
  db = openDatabase(path);
  assert(queryInt(db.get(), "PRAGMA user_version") == 99);
  assert(schemaSnapshot(db.get()) == schemaBefore);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 0);
  assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores") == 0);
}

void testInvalidProvenanceRejectsScoreWrites(
    const std::filesystem::path &root) {
  const auto path = root / "invalid-provenance-write" / "score.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  const auto meta = sampleMeta(root, "invalid-provenance-write");
  const auto state = sampleState(11, 2);
  CoursePlaySession session;
  session.courseId = 53;
  session.courseName = "Invalid provenance course";
  session.entries.push_back({.meta = meta});

  const auto assertRejectedWithoutRows = [&](const ScoreProvenance &value) {
    const std::uint64_t revisionBefore = helper.GetRevision();
    assert(!helper.SaveScore(meta, state, value));
    assert(!helper.SaveCourseScore(session, state, 1, 1, value));
    assert(helper.GetRevision() == revisionBefore);

    auto db = openDatabase(path);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM scores") == 0);
    assert(queryInt(db.get(), "SELECT COUNT(*) FROM course_scores") == 0);
  };

  auto futureSchema = sampleProvenance("future-schema");
  futureSchema.schemaVersion = ScoreProvenance::kSchemaVersion + 1;
  assertRejectedWithoutRows(futureSchema);

  auto invalidEnum = sampleProvenance("invalid-enum");
  invalidEnum.gaugeType = static_cast<GaugeType>(999);
  assertRejectedWithoutRows(invalidEnum);

  auto futureRuleset = sampleProvenance("future-ruleset");
  futureRuleset.ruleset.id = "future-ruleset";
  futureRuleset.ruleset.version = RulesetDescriptor::kCurrentVersion + 1;
  futureRuleset.eligibility = ScoreEligibility::Modified;
  assert(helper.SaveScore(meta, state, futureRuleset));
  auto db = openDatabase(path);
  const auto retained = readStoredProvenance(db.get(), "scores", 1);
  assert(retained.ruleset == futureRuleset.ruleset);
  assert(!isSupportedRulesetDescriptor(retained.ruleset));
}

void testInvalidProvenanceDoesNotCreateScoreDatabase(
    const std::filesystem::path &root) {
  auto invalid = sampleProvenance("no-database");
  invalid.schemaVersion = ScoreProvenance::kSchemaVersion + 1;
  const auto meta = sampleMeta(root, "no-database");
  const auto state = sampleState(7, 1);

  const auto chartPath = root / "invalid-chart-no-database" / "score.db";
  ScoreRepository chartHelper(chartPath);
  assert(!chartHelper.SaveScore(meta, state, invalid));
  assert(!std::filesystem::exists(chartPath));

  CoursePlaySession session;
  session.courseId = 54;
  session.courseName = "Invalid provenance no database";
  session.entries.push_back({.meta = meta});
  const auto coursePath = root / "invalid-course-no-database" / "score.db";
  ScoreRepository courseHelper(coursePath);
  assert(!courseHelper.SaveCourseScore(session, state, 1, 1, invalid));
  assert(!std::filesystem::exists(coursePath));
}

void testFutureScoreWritesPreservePersistentDatabaseState(
    const std::filesystem::path &root) {
  const auto meta = sampleMeta(root, "future-persistent-state");
  const auto state = sampleState(8, 2);
  const auto provenance = sampleProvenance("future-persistent-state");
  CoursePlaySession session;
  session.courseId = 56;
  session.courseName = "Future persistent state course";
  session.entries.push_back({.meta = meta});

  const auto assertUnchanged = [&](const std::filesystem::path &path,
                                   const auto &operation) {
    createFutureSentinelDatabase(path);
    const auto before = persistentDatabaseSnapshot(path);
    operation(path);
    const auto after = persistentDatabaseSnapshot(path);
    assert(after == before);
  };

  assertUnchanged(root / "future-save-score" / "score.db",
                  [&](const auto &path) {
                    ScoreRepository helper(path);
                    assert(!helper.SaveScore(meta, state, provenance));
                  });
  assertUnchanged(
      root / "future-save-course-score" / "score.db", [&](const auto &path) {
        ScoreRepository helper(path);
        assert(!helper.SaveCourseScore(session, state, 1, 1, provenance));
      });
  assertUnchanged(root / "future-direct-score" / "score.db",
                  [&](const auto &path) {
                    ScoreRepository helper(path);
                    assert(!helper.EnsureSchema());
                  });
  assertUnchanged(root / "future-direct-course-score" / "score.db",
                  [&](const auto &path) {
                    ScoreRepository helper(path);
                    assert(!helper.EnsureSchema());
                  });
}

void testFutureScorePreflightPreservesRawDatabaseFamily(
    const std::filesystem::path &root) {
#if !TARGET_OS_WINDOWS
  const auto meta = sampleMeta(root, "future-raw-preflight");
  const auto state = sampleState(8, 2);
  const auto provenance = sampleProvenance("future-raw-preflight");
  CoursePlaySession session;
  session.courseId = 57;
  session.courseName = "Future raw preflight course";
  session.entries.push_back({.meta = meta});

  const auto assertRejectedWithoutFamilyMutation =
      [&](FutureDatabaseState databaseState, const std::string &operationName,
          const auto &operation) {
        const auto path =
            root / "future-raw-score" /
            (operationName + "-" + futureDatabaseStateName(databaseState)) /
            "score.db";
        createFutureDatabaseState(path, databaseState);
        const auto before = rawDatabaseFamilySnapshot(path);
        const bool rejected = operation(path);
        const auto after = rawDatabaseFamilySnapshot(path);
        assert(after == before);
        assert(rejected);
      };

  constexpr std::array states = {FutureDatabaseState::WalAfterExit,
                                 FutureDatabaseState::HotJournal,
                                 FutureDatabaseState::Delete};
  for (const FutureDatabaseState databaseState : states) {
    assertRejectedWithoutFamilyMutation(
        databaseState, "connect", [&](const auto &path) {
          ScoreRepository helper(path);
          return !helper.EnsureSchema();
        });
    assertRejectedWithoutFamilyMutation(
        databaseState, "save-chart", [&](const auto &path) {
          ScoreRepository helper(path);
          return !helper.SaveScore(meta, state, provenance);
        });
    assertRejectedWithoutFamilyMutation(
        databaseState, "save-course", [&](const auto &path) {
          ScoreRepository helper(path);
          return !helper.SaveCourseScore(session, state, 1, 1, provenance);
        });
  }

  const auto directPath =
      root / "future-raw-score" / "direct-live-wal" / "score.db";
  auto directDb = openDatabase(directPath);
  execOrAbort(directDb.get(), "PRAGMA journal_mode=WAL");
  execOrAbort(directDb.get(), "PRAGMA wal_autocheckpoint=0");
  execOrAbort(directDb.get(), "CREATE TABLE sentinel(value TEXT)");
  execOrAbort(directDb.get(), "INSERT INTO sentinel VALUES ('unchanged')");
  execOrAbort(directDb.get(), "PRAGMA user_version=99");
  const auto directBefore = rawDatabaseFamilySnapshot(directPath);
  ScoreRepository directHelper(directPath);
  assert(!directHelper.SaveScore(meta, state, provenance));
  assert(!directHelper.SaveCourseScore(session, state, 1, 1, provenance));
  const auto directAfter = rawDatabaseFamilySnapshot(directPath);
  // Reading a live WAL database may update transient reader marks in -shm.
  // Durable files and application-visible state must remain unchanged.
  assert(sameDatabaseFamilyIgnoringWalSharedMemoryBytes(directAfter,
                                                        directBefore));
  assert(queryInt(directDb.get(), "PRAGMA user_version") == 99);
  assert(queryText(directDb.get(), "SELECT value FROM sentinel") ==
         "unchanged");
  assert(!tableExists(directDb.get(), "scores"));
  assert(!tableExists(directDb.get(), "course_scores"));
#else
  (void)root;
#endif
}

void testScorePreflightRejectsMalformedStatesAndAllowsCreation(
    const std::filesystem::path &root) {
  {
    const auto path = root / "preflight-negative-version" / "score.db";
    auto db = openDatabase(path);
    execOrAbort(db.get(), "PRAGMA user_version=-1");
    db.reset();
    const auto before = rawDatabaseFamilySnapshot(path);
    ScoreRepository helper(path);
    assert(!helper.EnsureSchema());
    assert(rawDatabaseFamilySnapshot(path) == before);
  }

  {
    const auto path = root / "preflight-stale-shm" / "score.db";
    createFutureSentinelDatabase(path);
    std::ofstream staleShm(path.string() + "-shm", std::ios::binary);
    staleShm << "stale-shm-without-wal";
    staleShm.close();
    const auto before = rawDatabaseFamilySnapshot(path);
    ScoreRepository helper(path);
    assert(!helper.EnsureSchema());
    assert(rawDatabaseFamilySnapshot(path) == before);
  }

  {
    const auto path = root / "preflight-zero-byte" / "score.db";
    std::filesystem::create_directories(path.parent_path());
    std::ofstream empty(path, std::ios::binary);
    empty.close();
    ScoreRepository helper(path);
    assert(helper.EnsureSchema());
    assert(std::filesystem::file_size(path) > 0);
  }

  {
    const auto path = root / "preflight-missing" / "score.db";
    ScoreRepository helper(path);
    assert(helper.EnsureSchema());
    assert(std::filesystem::exists(path));
  }

#if !TARGET_OS_WINDOWS
  {
    const auto path = root / "preflight-live-writer" / "score.db";
    withLiveWalWriter(path, 6, [&] {
      const auto before = rawDatabaseFamilySnapshot(path);
      ScoreRepository helper(path);
      assert(!helper.EnsureSchema());
      const auto after = rawDatabaseFamilySnapshot(path);
      assert(after == before);
    });
  }
#endif
}

int denyJournalModeAuthorizer(void *, int action, const char *first,
                              const char *, const char *, const char *) {
  return action == SQLITE_PRAGMA && first != nullptr &&
                 std::string_view(first) == "journal_mode"
             ? SQLITE_DENY
             : SQLITE_OK;
}

int installDenyJournalMode(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_set_authorizer(db, denyJournalModeAuthorizer, nullptr);
}

class ScopedDenyJournalModeAutoExtension {
public:
  ScopedDenyJournalModeAutoExtension() {
    sqlite3_reset_auto_extension();
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(
               installDenyJournalMode)) == SQLITE_OK);
  }
  ~ScopedDenyJournalModeAutoExtension() { sqlite3_reset_auto_extension(); }
};

void testEquivalentScoreAliasesRetainValidatedSession(
    const std::filesystem::path &root) {
#if !TARGET_OS_WINDOWS
  const auto path = root / "equivalent-alias" / "score.db";
  const auto hardLink = root / "equivalent-alias" / "score-hard-link.db";
  const auto symlink = root / "equivalent-alias" / "score-symlink.db";
  ScoreRepository helper(path);
  assert(helper.EnsureSchema());

  std::error_code linkError;
  std::filesystem::create_hard_link(path, hardLink, linkError);
  assert(!linkError);
  {
    ScopedDenyJournalModeAutoExtension denyJournalMode;
    std::string error;
    assert(helper.BindDatabasePath(hardLink, error));
  }
  assert(helper.GetDatabasePath() == hardLink);

  std::filesystem::create_symlink(hardLink, symlink, linkError);
  assert(!linkError);
  {
    ScopedDenyJournalModeAutoExtension denyJournalMode;
    helper.SetDatabasePath(symlink);
    assert(helper.EnsureSchema());
  }
  assert(helper.GetDatabasePath() == symlink);
#else
  (void)root;
#endif
}

void writeHeaderShapedCorruptDatabase(const std::filesystem::path &path) {
  std::filesystem::create_directories(path.parent_path());
  std::string bytes(4096, '\0');
  constexpr std::string_view magic("SQLite format 3\0", 16);
  std::copy(magic.begin(), magic.end(), bytes.begin());
  bytes[16] = 0x10;
  bytes[17] = 0;
  bytes[18] = 1;
  bytes[19] = 1;
  std::ofstream output(path, std::ios::binary);
  output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  output.close();
  assert(output);
}

void testScoreOwnedOpenRejectsRecoveryAndConfigurationRaces(
    const std::filesystem::path &root) {
#if !TARGET_OS_WINDOWS
  {
    const auto path = root / "wal-without-shm-future" / "score.db";
    createWalDatabaseWithVersion(path, 99);
    assert(std::filesystem::remove(path.string() + "-shm"));
    const auto before = rawDatabaseFamilySnapshot(path);
    ScoreRepository helper(path);
    assert(!helper.EnsureSchema());
    assert(rawDatabaseFamilySnapshot(path) == before);
  }
#endif

  {
    const auto path = root / "header-shaped-corrupt" / "score.db";
    writeHeaderShapedCorruptDatabase(path);
    const auto before = rawDatabaseFamilySnapshot(path);
    ScoreRepository helper(path);
    assert(!helper.EnsureSchema());
    assert(rawDatabaseFamilySnapshot(path) == before);
  }

  {
    const auto path = root / "required-pragma-error" / "score.db";
    auto db = openDatabase(path);
    execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT)");
    execOrAbort(db.get(), "PRAGMA user_version=8");
    db.reset();
    const auto before = rawDatabaseFamilySnapshot(path);
    ScopedDenyJournalModeAutoExtension denyJournalMode;
    ScoreRepository helper(path);
    assert(!helper.EnsureSchema());
    assert(rawDatabaseFamilySnapshot(path) == before);
  }
}

#if !TARGET_OS_WINDOWS
struct OwnedOpenRaceContext {
  std::filesystem::path path;
  std::optional<RawDatabaseFamilySnapshot> afterWriter;
};

void commitFutureVersionAfterSnapshot(void *rawContext) {
  auto &context = *static_cast<OwnedOpenRaceContext *>(rawContext);
  const pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    executeChildSqlAndExit(context.path, "PRAGMA wal_autocheckpoint=0;"
                                         "PRAGMA user_version=99;");
  }
  waitForSuccessfulChild(child);
  context.afterWriter = rawDatabaseFamilySnapshot(context.path);
}

bool failNoCheckpointConfiguration(sqlite3 *, void *, std::string &error) {
  error = "injected no-checkpoint failure";
  return false;
}
#endif

void testOwnedOpenClosesTheApprovalGapAndBoundsSnapshots(
    const std::filesystem::path &root) {
  static_assert(sqliteSnapshotFitsBudget(
      kMaximumSqliteSnapshotBytes - kSqliteSnapshotAuxiliaryReserveBytes, 0));
  static_assert(!sqliteSnapshotFitsBudget(
      kMaximumSqliteSnapshotBytes - kSqliteSnapshotAuxiliaryReserveBytes + 1,
      0));
  static_assert(!sqliteSnapshotFitsBudget(kMaximumSqliteSnapshotBytes / 2,
                                          kMaximumSqliteSnapshotBytes / 2));
  static_assert(sqliteSnapshotFitsBudget(
      kMaximumSqliteSnapshotBytes / 2 - kSqliteSnapshotAuxiliaryReserveBytes,
      kMaximumSqliteSnapshotBytes / 2));
  static_assert(!sqliteSnapshotFitsBudget(
      kMaximumSqliteSnapshotBytes / 2 - kSqliteSnapshotAuxiliaryReserveBytes,
      kMaximumSqliteSnapshotBytes / 2 + 1));
#if !TARGET_OS_WINDOWS
  {
    const auto path = root / "snapshot-budget-overflow" / "score.db";
    auto db = openDatabase(path);
    execOrAbort(db.get(), "CREATE TABLE sentinel(value TEXT)");
    db.reset();
    std::filesystem::resize_file(path,
                                 kMaximumSqliteSnapshotBytes -
                                     kSqliteSnapshotAuxiliaryReserveBytes + 1);

    std::string stateError;
    const auto before = readSqliteDatabaseFamilyState(path, stateError);
    assert(before.has_value());
    std::string preflightError;
    assert(!preflightSqliteUserVersion(path, 6, preflightError).has_value());
    assert(preflightError.find("partial SQLite page") != std::string::npos);
    const auto after = readSqliteDatabaseFamilyState(path, stateError);
    assert(after == before);
  }
  for (int version : {6, 5, 99}) {
    const auto path = root / ("large-logs-" + std::to_string(version)) /
                      "scores # ? %.db";
    createWalDatabaseWithVersion(path, version);
    std::filesystem::remove(path.string() + "-shm");
    // Keep the table, row and version only in the WAL. A sparse extension
    // crosses the scratch limit without requiring half a GiB in CI.
    std::filesystem::resize_file(path, kMaximumSqliteSnapshotBytes);
    std::string error;
    const auto before = readSqliteDatabaseFamilyState(path, error);
    assert(before && !(*before)[3].exists);
    const auto checked = preflightSqliteUserVersion(path, 6, error);
    if (version == 99) {
      assert(!checked && error.find("newer than supported") != std::string::npos);
    } else {
      assert(checked == version);
    }
    assert(readSqliteDatabaseFamilyState(path, error) == before);
    auto db = openDatabase(path);
    assert(queryInt(db.get(), "SELECT count(*) FROM sentinel WHERE value='unchanged'") == 1);
  }
  {
    const auto path = root / "large-clean" / "scores.db";
    auto db = openDatabase(path);
    execOrAbort(db.get(), "PRAGMA journal_mode=WAL; CREATE TABLE sentinel(value);"
                          "INSERT INTO sentinel VALUES(150); PRAGMA user_version=6;");
    db.reset();
    for (const auto size : {kMaximumSqliteSnapshotBytes -
                                kSqliteSnapshotAuxiliaryReserveBytes,
                            kMaximumSqliteSnapshotBytes}) {
      std::filesystem::resize_file(path, size);
      std::string error;
      const auto before = readSqliteDatabaseFamilyState(path, error);
      assert(before && !(*before)[2].exists && !(*before)[3].exists);
      assert(preflightSqliteUserVersion(path, 6, error) == 6);
      assert(readSqliteDatabaseFamilyState(path, error) == before);
    }
  }

  {
    const auto path = root / "owned-open-race" / "score.db";
    createWalDatabaseWithVersion(path, 6);
    OwnedOpenRaceContext context{.path = path};
    SqliteValidatedOpenHooks hooks;
    hooks.context = &context;
    hooks.afterSnapshotValidated = commitFutureVersionAfterSnapshot;
    std::string error;
    SqliteConnectionHandle connection(
        openValidatedSqliteDatabase(path, 6, false, error, hooks));
    assert(!connection);
    assert(context.afterWriter.has_value());
    assert(rawDatabaseFamilySnapshot(path) == *context.afterWriter);
  }

  {
    const auto path = root / "wal-without-shm-config-error" / "score.db";
    createWalDatabaseWithVersion(path, 6);
    assert(std::filesystem::remove(path.string() + "-shm"));
    const auto before = rawDatabaseFamilySnapshot(path);
    SqliteValidatedOpenHooks hooks;
    hooks.configureNoCheckpoint = failNoCheckpointConfiguration;
    std::string error;
    SqliteConnectionHandle connection(
        openValidatedSqliteDatabase(path, 6, false, error, hooks));
    assert(!connection);
    assert(rawDatabaseFamilySnapshot(path) == before);
  }
#else
  (void)root;
#endif
}

void testLargeWalPreflightPreservesFamily(const std::filesystem::path &root) {
#if !TARGET_OS_WINDOWS
  const auto walPath = root / "preflight-large-wal" / "score.db";
  createLargeFutureWalDatabase(walPath);
  const auto before = rawDatabaseFamilySnapshot(walPath);
  ScoreRepository helper(walPath);
  assert(!helper.EnsureSchema());
  assert(rawDatabaseFamilySnapshot(walPath) == before);
#else
  (void)root;
#endif
}

void testValidatedOpenCheckpointPolicy(const std::filesystem::path &root) {
  const auto policyPath = root / "validated-open-policy" / "score.db";
  std::filesystem::create_directories(policyPath.parent_path());

  std::string errorMessage;
  SqliteValidatedOpenPolicy policy{
      .enableForeignKeys = false,
      .disableCheckpointOnClose = false,
  };
  SqliteConnectionHandle policyConnection(openValidatedSqliteDatabase(
      policyPath, 3, policy, errorMessage));
  assert(policyConnection);
  int noCheckpointOnClose = -1;
  assert(sqlite3_db_config(policyConnection.get(),
                           SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, -1,
                           &noCheckpointOnClose) == SQLITE_OK);
  assert(noCheckpointOnClose == 0);
  policyConnection.reset();

  const auto compatibilityPath =
      root / "validated-open-compatibility" / "score.db";
  std::filesystem::create_directories(compatibilityPath.parent_path());
  errorMessage.clear();
  SqliteConnectionHandle compatibilityConnection(openValidatedSqliteDatabase(
      compatibilityPath, 3, false, errorMessage));
  assert(compatibilityConnection);
  noCheckpointOnClose = -1;
  assert(sqlite3_db_config(compatibilityConnection.get(),
                           SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, -1,
                           &noCheckpointOnClose) == SQLITE_OK);
  assert(noCheckpointOnClose == 1);
}

} // namespace

void testTestFlight166ScoreMigration(const std::filesystem::path &root) {
  const auto path=root/"testflight166-scores.db";
  const auto meta=sampleMeta(root,"release166");
  const auto provenance=sampleProvenance("release166");
  {
    ScoreRepository repository(path);
    assert(repository.EnsureSchema());
    assert(repository.SaveScore(meta,sampleState(90,10),provenance));
    assert(repository.SaveScore(meta,sampleState(80,20),ScoreProvenance::Legacy()));
    auto modified=provenance; modified.practice=true; modified.eligibility=ScoreEligibility::Modified;
    assert(repository.SaveScore(meta,sampleState(95,5),modified));
    CoursePlaySession course;
    course.courseId=166; course.courseName="Release course"; course.constraintJson="{}";
    course.longNoteMode=2; course.entries.push_back({.meta=meta});
    course.courseKey=course_identity::makeCourseKey(course);
    assert(repository.SaveCourseScore(course,sampleState(90,10),1,1,provenance));
  }
  testflight166::install(path,"scores.sql");
  {
    // Build 166's selector created this trigger through an attached score_db.
    // Its stored ON score_db.scores must be repaired before schema mutations.
    sqlite3 *memory=nullptr;
    assert(sqlite3_open(":memory:",&memory)==SQLITE_OK);
    SqliteConnectionHandle attached(memory);
    SqliteStatementHandle attach;
    assert(prepareSqliteStatement(attached.get(),"ATTACH DATABASE ? AS score_db",attach)==SQLITE_OK);
    assert(bindSqliteText(attach,1,path.string()) && sqlite3_step(attach)==SQLITE_DONE);
    attach.reset();
    auto sql=queryText(attached.get(),"SELECT sql FROM score_db.sqlite_master WHERE name='score_sha256_summary_after_insert'");
    sql.insert(std::string("CREATE TRIGGER ").size(),"score_db.");
    const auto on=sql.find("AFTER INSERT ON scores"); assert(on!=std::string::npos);
    sql.insert(on+std::string("AFTER INSERT ON ").size(),"score_db.");
    execOrAbort(attached.get(),"DROP TRIGGER score_db.score_sha256_summary_after_insert");
    execOrAbort(attached.get(),sql);
  }
  auto db=openDatabase(path);
  assert(queryInt(db.get(),"PRAGMA user_version")==14);
  execOrAbort(db.get(),"UPDATE scores SET clear_type=150 WHERE id=2; UPDATE course_scores SET clear_type=150;"
      "CREATE TABLE profile_extension(key TEXT PRIMARY KEY,value BLOB);"
      "INSERT INTO profile_extension VALUES('opaque',X'000102ff');");
  const auto original=testflight166::snapshot(db.get());
  const auto expected=testflight166::snapshot(db.get(),true);
  const auto schema=testflight166::schemaSnapshot(db.get());
  const auto deny=[](void *,int action,const char *name,const char *,const char *,const char *) {
    return action==SQLITE_CREATE_TABLE && name && std::string_view(name)=="score_v15_migration_state"
        ? SQLITE_DENY : SQLITE_OK;
  };
  assert(sqlite3_set_authorizer(db.get(),deny,nullptr)==SQLITE_OK);
  assert(!score_repository_detail::EnsureSchemaOnConnection(db.get(),{}));
  assert(sqlite3_set_authorizer(db.get(),nullptr,nullptr)==SQLITE_OK);
  assert(queryInt(db.get(),"PRAGMA user_version")==14);
  assert(testflight166::snapshot(db.get())==original && testflight166::schemaSnapshot(db.get())==schema);
  db.reset();
  ScoreRepository upgraded(path);
  assert(upgraded.EnsureSchema());
  db=openDatabase(path);
  assert(queryInt(db.get(),"PRAGMA user_version")==ScoreRepository::kCurrentSchemaVersion);
  testflight166::preserved(expected,testflight166::snapshot(db.get()),
      {"score_sha256_clear_rank_cache","score_sha256_best_score_cache"});
  assert(queryInt(db.get(),"SELECT count(*) FROM goal_combo_best WHERE combo_break=1")==1);
  assert(upgraded.LoadBestScore(meta));
  const auto rows=testflight166::snapshot(db.get());
  const auto migratedSchema=testflight166::schemaSnapshot(db.get());
  assert(upgraded.EnsureSchema());
  assert(testflight166::snapshot(db.get())==rows && testflight166::schemaSnapshot(db.get())==migratedSchema);
}

int main() {
  const auto root = std::filesystem::temp_directory_path() /
                    "asobmashow_score_provenance_db_tests";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root);

  testTestFlight166ScoreMigration(root);
  testNullableLegacyScoreRepairSurvivesRebuild(root);
  testFreshScoreSchemaMatchesUpgradedColumnsAndIndexes(root);
  testExistingScoreRepairsCommitOnceAndRollbackTogether(root);
  testCurrentScoreReopenSkipsCompletedRepairs(root);
  testFreshScoreInitializationSkipsHistoricalRewrites(root);
  testLegacyScoreUpgradeKeepsChartLookupOffCallerConnection(root);
  testVersion8MigrationAddsCurrentScoreIdentity(root);
  testStaleVersionRecognizesAppliedAttemptIdentity(root);
  testStaleVersionRejectsPartialAttemptIdentity(root);
  testCurrentVersionRejectsMissingAttemptIdentityIndexWithoutMutation(root);
  testCurrentVersionRejectsMalformedAttemptIdentityIndexes(root);
  testCachedHelperRevalidatesAttemptIdentitySchema(root);
  testFutureVersionRejectsBeforeAttemptIdentityInspection(root);
  testLegacyNullAttemptScoresRemainRepeatable(root);
  testProjectedScoreIsIdempotent(root);
  testProjectedScoreConflictDoesNotMutateExistingRow(root);
  testProjectedScoreUsesReplayTimestamp(root);
  testRecentScoreImprovementsMatchScoreLogDayFolders(root);
  testRecentScoreImprovementsCompareApplicableLongNoteModes(root);
  testRecentScoreImprovementsUseLocalCalendarDays(root);
  testChartScoreHistoryMatchesPinnedScoreDataUpdateRules(root);
  testPlayerHistoryUsesPinnedLastPlayableNoteDuration(root);
  testIndexedDurationBackfill(root);
  testUpgradeFromVersion11BackfillsLocalPlayDuration(root);
  testVersion13RetriesDurationBackfillAfterChartMetadataRebuild(root);
  testVersion13RetriesDurationBackfillAfterEmptyChartLibrary(root);
  testVersion13RetriesDurationBackfillAfterChartAttachFailure(root);
  testDeferredDurationMigrationRebuildsSummariesOnlyOnce(root);
  testProjectedRetryUpdatesSummaryCachesOnce(root);
  testBestScoreLoadsKpoorInclusiveBadPoints(root);
  testBestScoreCanFilterExactRuleset(root);
  testPreviousBestExcludesExactAttemptAtSameTimestamp(root);
  testReplayComparisonsStayBeforeTheRecordedAttempt(root);
  testBestClearScoreIsIndependentFromBestScore(root);
  testBestClearScoreUsesPresentableLocalLamp(root);
  testProjectedScoreValidatesStoredTypesAndCanonicalProvenance(root);
  testUnrelatedScoreConstraintIsStorageFailure(root);
  testAttemptIdentityShadowConstraintIsStorageFailure(root);
  testVersion4MigrationPreservesOutcomesAndRows(root);
  testVersion5MigrationPreservesRawCourseEvidence(root);
  testVersion6MigrationIsSavepointSafeAndAtomic(root);
  testVersion7MigrationRepairsPopulatedScoreSummariesExactlyOnce(root);
  testLegacyClassicLongNoteLampFallback();
  testCourseWritesUseAuthoritativeKeysAndExactMode(root);
  testCourseRecallUsesHistoricalScoreAndLamp(root);
  testCourseReadsAreKeyAndModeAuthoritative(root);
  testCourseLampCacheSeparatesKeysIdsAndModes(root);
  testCourseRecoveryUsesStrongestCommonEvidenceAndOwnsResult(root);
  testCourseRecoveryFailsClosedOnAmbiguityAndFailure(root);
  testIgnoredRecoveryUpdateDoesNotAdvanceRevision(root);
  testFutureVersionIsRejected(root);
  testChartAndCourseRoundTripAndPathIsolation(root);
  testCourseSelectorOptionScoresMatchBeatorajaBuckets(root);
  testVersion14CourseBadPointsMigration(root);
  testCurrentCourseBadPointsSchemaFailsClosed(root);
  testParityUpdateKeepsPreviousBestScores(root);
  testPreviousRulesetScoresRemainHistoryButNotBest(root);
  testModifiedPlaybackDoesNotUpdateBestScores(root);
  testVersion8MigrationReclassifiesBeatorajaValidScores(root);
  testFutureVersionRejectsWithoutSchemaMutation(root);
  testLegacyPublicWriteEntryPointsEnsureUnifiedSchema(root);
  testFutureVersionRejectsDirectScoreWrites(root);
  testInvalidProvenanceRejectsScoreWrites(root);
  testInvalidProvenanceDoesNotCreateScoreDatabase(root);
  testFutureScoreWritesPreservePersistentDatabaseState(root);
  testFutureScorePreflightPreservesRawDatabaseFamily(root);
  testScorePreflightRejectsMalformedStatesAndAllowsCreation(root);
  testEquivalentScoreAliasesRetainValidatedSession(root);
  testScoreOwnedOpenRejectsRecoveryAndConfigurationRaces(root);
  testOwnedOpenClosesTheApprovalGapAndBoundsSnapshots(root);
  testLargeWalPreflightPreservesFamily(root);
  testValidatedOpenCheckpointPolicy(root);

  std::filesystem::remove_all(root);
  std::cout << "score provenance database tests passed\n";
  return 0;
}
