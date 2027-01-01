#include "../recap/PlayRecapQuery.h"
#include "ScoreRepository.h"
#include "../goals/GaugeRecommendationStore.h"
#include "../kombo/KomboStore.h"
#include <random>
#include "ScoreRepositoryInternal.h"

#include "../BmsMetadataText.h"
#include "ChartRepository.h"
#include "ChartSqlExpressions.h"
#include "../CoursePlaySession.h"
#include "../LongNoteModeUtils.h"
#include "../ProfileDatabaseActivity.h"
#include "../replay/ReplayOption.h"
#include "ReplayRepository.h"
#include "../ResultContracts.h"
#include "../ResultPersistenceModel.h"
#include "ScoreCacheQueries.h"
#include "SqliteRAII.h"
#include "../Utils.h"
#include "../Uuid.h"
#include "../path.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
std::atomic<std::uint64_t> gScoreRevision{1};
using asobmshow::bms_metadata::normalizedHash;
using asobmshow::chart_sql::chartSourceArchiveSizeExpr;
using asobmshow::chart_sql::chartSourcePriorityExpr;
using asobmshow::chart_sql::normalizedSqlHash;

void logSqlErrorText(const char *context, const std::string &error) {
  SDL_Log("SQL error while %s: %s", context, error.c_str());
}

void logSqlError(const char *context, sqlite3 *db) {
  logSqlErrorText(context, sqliteDatabaseError(db));
}

int judgeCount(const RhythmState &state, Judgement judgement) {
  const auto it = state.judgeCount.find(judgement);
  return it == state.judgeCount.end() ? 0 : it->second;
}

std::optional<int> chartLibraryVersion(sqlite3 *db) {
  int moved = 0;
  if (sqlite3_file_control(db, "main", SQLITE_FCNTL_HAS_MOVED, &moved) == SQLITE_OK && moved)
    return std::nullopt;
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(db, "PRAGMA main.data_version", statement) != SQLITE_OK ||
      sqlite3_step(statement) != SQLITE_ROW || sqlite3_column_type(statement, 0) != SQLITE_INTEGER)
    return std::nullopt;
  return sqlite3_column_int(statement, 0);
}

// Keep an idle read-only connection only if a legacy course actually needs
// catalog durations. A data_version is comparable only on the same connection.
class ChartDurationLookup final {
public:
  explicit ChartDurationLookup(const std::filesystem::path &path) : path_(path) {}

  std::optional<std::int64_t> duration(const ScoreStageProvenance &stage) {
    if (!cacheable || (stage.chartSha256.empty() && stage.chartMd5.empty())) return {};
    if (!library) {
      sqlite3 *raw = nullptr;
      const int rc = sqlite3_open_v2(fspath_to_utf8(path_).c_str(), &raw,
                                     SQLITE_OPEN_READONLY | SQLITE_OPEN_PRIVATECACHE, nullptr);
      library.reset(raw);
      if (rc != SQLITE_OK) {
        cacheable = false;
        return {};
      }
      version = chartLibraryVersion(raw);
      constexpr const char *query =
          "SELECT MIN(2147483647, MAX(0, CAST(length / 1000000 AS INTEGER))) "
          "FROM chart_meta WHERE "
          "((?1 <> '' AND lower(trim(sha256)) = lower(trim(?1))) OR "
          "(?2 <> '' AND lower(trim(md5)) = lower(trim(?2)))) "
          "ORDER BY CASE WHEN ?1 <> '' AND lower(trim(sha256)) = "
          "lower(trim(?1)) THEN 0 ELSE 1 END, source_priority, "
          "source_archive_size, path LIMIT 1";
      if (!prepareSqliteStatementLogged(raw, query, statement_,
              "preparing historical course duration lookup", logSqlErrorText)) {
        cacheable = false;
        return {};
      }
    }
    if (sqlite3_reset(statement_) != SQLITE_OK ||
        !bindSqliteText(statement_, 1, stage.chartSha256) ||
        !bindSqliteText(statement_, 2, stage.chartMd5)) {
      cacheable = false;
      return {};
    }
    const int rc = sqlite3_step(statement_);
    if (rc == SQLITE_DONE) return {};
    // A missing duration is local to this stage. Keep looking up the rest
    // of the course and invalidate the history when chart metadata changes.
    if (rc == SQLITE_ROW && sqlite3_column_type(statement_, 0) == SQLITE_NULL)
      return {};
    if (rc != SQLITE_ROW || sqlite3_column_type(statement_, 0) != SQLITE_INTEGER) {
      cacheable = false;
      return {};
    }
    return sqlite3_column_int64(statement_, 0);
  }

  SqliteConnectionHandle library;
  std::optional<int> version;
  bool cacheable = true;
private:
  const std::filesystem::path &path_;
  SqliteStatementHandle statement_;
};

PlayerScoreHistorySnapshot loadPlayerHistory(sqlite3 *db, ChartDurationLookup &chartDurations,
                                            bool &complete);

bool serializeProvenanceForWrite(const ScoreProvenance &provenance,
                                 const char *scoreKind,
                                 std::string &provenanceJson) {
  std::string provenanceError;
  const auto serialized =
      serializeValidatedScoreProvenance(provenance, provenanceError);
  if (!serialized.has_value()) {
    SDL_Log("Refusing to save %s with invalid provenance: %s", scoreKind,
            provenanceError.c_str());
    return false;
  }
  provenanceJson = *serialized;
  return true;
}

bool bindSqliteTextView(sqlite3_stmt *stmt, int index, std::string_view value) {
  if (value.size() >
      static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    return false;
  }
  return sqlite3_bind_text(stmt, index, value.data(),
                           static_cast<int>(value.size()),
                           SQLITE_TRANSIENT) == SQLITE_OK;
}

bool isAttemptIdentityUniqueConstraint(int extendedError,
                                       std::string_view diagnostic) {
  return extendedError == SQLITE_CONSTRAINT_UNIQUE &&
         diagnostic == "UNIQUE constraint failed: scores.attempt_id";
}

std::int64_t
scorePlayDurationSeconds(const result_persistence::ChartScoreWrite &score) {
  bms_parser::ChartMeta identity;
  identity.MD5 = score.chartMd5;
  identity.SHA256 = score.chartSha256;
  const ScoreStageProvenance *stage =
      score_provenance::uniqueStageForChart(score.provenance, identity);
  return stage == nullptr ? 0 : stage->playDurationSeconds;
}

score_repository_detail::ScoreWriteOutcome insertScoreWriteOnConnectionImpl(
    sqlite3 *db, const result_persistence::ChartScoreWrite &score,
    std::optional<std::string_view> attemptId,
    std::optional<std::string_view> createdAt,
    const std::string &provenanceJson,
    const score_repository_detail::ScoreStorageMetadata &storage) {
  using score_repository_detail::ScoreWriteStatus;
  if (!result_persistence::hasProjectableChartIdentity(score)) {
    SDL_LogCritical(SDL_LOG_CATEGORY_APPLICATION,
                    "Refusing to save score without a projectable chart "
                    "identity: %s",
                    score.chartPath.c_str());
    std::abort();
  }

  std::string query =
      "INSERT INTO scores ("
      "chart_path, chart_md5, chart_sha256, ln_mode, chart_title, "
      "chart_artist, score, max_score, max_combo, combo_break, pgreat, great, "
      "good, bad, poor, kpoor, fast, slow, final_gauge, clear_type, "
      "play_duration_seconds, bad_points, average_judge_micros, "
      "ruleset_version, eligibility, provenance_json, attempt_id, "
      "score_source, source_provider_id, source_server_origin, "
      "source_remote_score_id, source_sync_generation";
  if (createdAt.has_value()) {
    query += ", created_at";
  }
  query += ") VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, "
           "?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?";
  if (createdAt.has_value()) {
    query += ", ?";
  }
  query += ")";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "preparing score insert",
                                    logSqlErrorText)) {
    return {.diagnostic = "could not prepare the score insert"};
  }

  bool bound = true;
  int bindIndex = 1;
  const auto bindText = [&](std::string_view value) {
    const bool result = bindSqliteTextView(stmt.get(), bindIndex++, value);
    bound = bound && result;
  };
  const auto bindInt = [&](int value) {
    const bool result =
        sqlite3_bind_int(stmt.get(), bindIndex++, value) == SQLITE_OK;
    bound = bound && result;
  };

  bindText(score.chartPath);
  bindText(score.chartMd5);
  bindText(score.chartSha256);
  bindInt(score.longNoteMode);
  bindText(score.chartTitle);
  bindText(score.chartArtist);
  bindInt(score.score);
  bindInt(score.maxScore);
  bindInt(score.maxCombo);
  bindInt(score.comboBreak);
  bindInt(score.pGreat);
  bindInt(score.great);
  bindInt(score.good);
  bindInt(score.bad);
  bindInt(score.poor);
  bindInt(score.kPoor);
  bindInt(score.fast);
  bindInt(score.slow);
  bound = bound && sqlite3_bind_double(stmt.get(), bindIndex++,
                                       score.finalGauge) == SQLITE_OK;
  bindInt(normalizeClearLamp(score.clearType));
  bound = bound && sqlite3_bind_int64(stmt.get(), bindIndex++,
                                       scorePlayDurationSeconds(score)) ==
                       SQLITE_OK;
  const std::optional<int> badPoints =
      storage.source == ScoreStorageSource::LocalGameplay
          ? std::optional<int>(score.badPoints.value_or(
                score.bad + score.poor + score.kPoor))
          : storage.badPoints;
  if (badPoints) {
    bindInt(*badPoints);
  } else {
    bound = bound && sqlite3_bind_null(stmt.get(), bindIndex++) == SQLITE_OK;
  }
  if (storage.averageJudgeMicros) {
    bound = bound && sqlite3_bind_int64(stmt.get(), bindIndex++,
                                        *storage.averageJudgeMicros) ==
                         SQLITE_OK;
  } else {
    bound = bound && sqlite3_bind_null(stmt.get(), bindIndex++) == SQLITE_OK;
  }
  bindInt(score.provenance.ruleset.version);
  bindInt(static_cast<int>(score.provenance.eligibility));
  bindText(provenanceJson);
  if (attemptId.has_value()) {
    bindText(*attemptId);
  } else {
    bound = bound && sqlite3_bind_null(stmt.get(), bindIndex++) == SQLITE_OK;
  }
  bindInt(static_cast<int>(storage.source));
  const auto bindOptionalText = [&](std::optional<std::string_view> value) {
    if (value.has_value()) {
      bindText(*value);
    } else {
      bound = bound && sqlite3_bind_null(stmt.get(), bindIndex++) == SQLITE_OK;
    }
  };
  bindOptionalText(storage.providerId);
  bindOptionalText(storage.serverOrigin);
  bindOptionalText(storage.remoteScoreId);
  if (storage.syncGeneration.has_value()) {
    bound = bound && sqlite3_bind_int64(stmt.get(), bindIndex++,
                               *storage.syncGeneration) == SQLITE_OK;
  } else {
    bound = bound && sqlite3_bind_null(stmt.get(), bindIndex++) == SQLITE_OK;
  }
  if (createdAt.has_value()) {
    bindText(*createdAt);
  }
  const int expectedBindIndex = createdAt.has_value() ? 34 : 33;
  if (!bound || bindIndex != expectedBindIndex) {
    logSqlError("binding score insert", db);
    return {.diagnostic = "could not bind the score insert"};
  }

  const int rc = sqlite3_step(stmt.get());
  const int extendedError = sqlite3_extended_errcode(db);
  const std::string error = sqliteDatabaseError(db);
  stmt.reset();
  if (rc == SQLITE_DONE) {
    return {.status = ScoreWriteStatus::Inserted};
  }

  logSqlErrorText("saving score", error);
  if (!attemptId.has_value() &&
      storage.source == ScoreStorageSource::LocalGameplay &&
      extendedError == SQLITE_CONSTRAINT_NOTNULL) {
    std::abort();
  }
  if (attemptId.has_value() &&
      isAttemptIdentityUniqueConstraint(extendedError, error)) {
    return {.status = ScoreWriteStatus::AttemptIdentityCollision,
            .diagnostic = error};
  }
  return {.status = ScoreWriteStatus::StorageFailure,
          .diagnostic = "could not save the score: " + error};
}

bool readStrictScoreText(sqlite3_stmt *stmt, int column, std::string &value,
                         bool allowEmpty = true) {
  if (sqlite3_column_type(stmt, column) != SQLITE_TEXT) {
    return false;
  }
  value = sqliteColumnString(stmt, column);
  return allowEmpty || !value.empty();
}

bool readStrictScoreInteger(sqlite3_stmt *stmt, int column, int &value) {
  if (sqlite3_column_type(stmt, column) != SQLITE_INTEGER) {
    return false;
  }
  const sqlite3_int64 stored = sqlite3_column_int64(stmt, column);
  if (stored < static_cast<sqlite3_int64>(std::numeric_limits<int>::min()) ||
      stored > static_cast<sqlite3_int64>(std::numeric_limits<int>::max())) {
    return false;
  }
  value = static_cast<int>(stored);
  return true;
}

result_persistence::ProjectionOutcome classifyProjectedScoreCollision(
    sqlite3 *db, const result_persistence::PendingChartScoreWrite &pending,
    const std::string &expectedProvenanceJson) {
  using result_persistence::ProjectionOutcome;
  using result_persistence::ProjectionStatus;

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db,
          "SELECT attempt_id, chart_path, chart_md5, chart_sha256, ln_mode, "
          "chart_title, chart_artist, score, max_score, max_combo, "
          "combo_break, pgreat, great, good, bad, poor, kpoor, fast, slow, "
          "final_gauge, clear_type, play_duration_seconds, ruleset_version, "
          "eligibility, "
          "provenance_json, created_at, average_judge_micros, bad_points FROM scores "
          "WHERE attempt_id = ?",
          stmt, "preparing projected score collision lookup",
          logSqlErrorText) ||
      !bindSqliteText(stmt.get(), 1, pending.attemptId)) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "could not query the projected score collision"};
  }

  const int rc = sqlite3_step(stmt.get());
  if (rc == SQLITE_DONE) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic =
                "score attempt identity collision has no matching row"};
  }
  if (rc != SQLITE_ROW) {
    logSqlError("reading projected score collision", db);
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "could not read the projected score collision"};
  }

  std::string storedAttemptId;
  result_persistence::ChartScoreWrite stored;
  int indexedRulesetVersion = 0;
  int indexedEligibility = 0;
  std::int64_t storedPlayDurationSeconds = 0;
  std::string storedProvenanceJson;
  std::string storedCreatedAt;
  if (!readStrictScoreText(stmt.get(), 0, storedAttemptId, false) ||
      !readStrictScoreText(stmt.get(), 1, stored.chartPath) ||
      !readStrictScoreText(stmt.get(), 2, stored.chartMd5) ||
      !readStrictScoreText(stmt.get(), 3, stored.chartSha256, false) ||
      !readStrictScoreInteger(stmt.get(), 4, stored.longNoteMode) ||
      !readStrictScoreText(stmt.get(), 5, stored.chartTitle) ||
      !readStrictScoreText(stmt.get(), 6, stored.chartArtist) ||
      !readStrictScoreInteger(stmt.get(), 7, stored.score) ||
      !readStrictScoreInteger(stmt.get(), 8, stored.maxScore) ||
      !readStrictScoreInteger(stmt.get(), 9, stored.maxCombo) ||
      !readStrictScoreInteger(stmt.get(), 10, stored.comboBreak) ||
      !readStrictScoreInteger(stmt.get(), 11, stored.pGreat) ||
      !readStrictScoreInteger(stmt.get(), 12, stored.great) ||
      !readStrictScoreInteger(stmt.get(), 13, stored.good) ||
      !readStrictScoreInteger(stmt.get(), 14, stored.bad) ||
      !readStrictScoreInteger(stmt.get(), 15, stored.poor) ||
      !readStrictScoreInteger(stmt.get(), 16, stored.kPoor) ||
      !readStrictScoreInteger(stmt.get(), 17, stored.fast) ||
      !readStrictScoreInteger(stmt.get(), 18, stored.slow) ||
      sqlite3_column_type(stmt.get(), 19) != SQLITE_FLOAT ||
      !readStrictScoreInteger(stmt.get(), 20, stored.clearType) ||
      sqlite3_column_type(stmt.get(), 21) != SQLITE_INTEGER ||
      !readStrictScoreInteger(stmt.get(), 22, indexedRulesetVersion) ||
      !readStrictScoreInteger(stmt.get(), 23, indexedEligibility) ||
      !readStrictScoreText(stmt.get(), 24, storedProvenanceJson, false) ||
      !readStrictScoreText(stmt.get(), 25, storedCreatedAt, false) ||
      (sqlite3_column_type(stmt.get(), 26) != SQLITE_NULL &&
       sqlite3_column_type(stmt.get(), 26) != SQLITE_INTEGER)) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "stored projected score has invalid SQLite value types"};
  }

  int storedBadPoints = 0;
  const int expectedBadPoints = pending.score.badPoints.value_or(
      pending.score.bad + pending.score.poor + pending.score.kPoor);
  if (!readStrictScoreInteger(stmt.get(), 27, storedBadPoints) ||
      storedBadPoints != expectedBadPoints) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "stored projected score BP differs from the attempted payload"};
  }
  stored.badPoints = pending.score.badPoints;

  const double storedGauge = sqlite3_column_double(stmt.get(), 19);
  if (!std::isfinite(storedGauge) ||
      storedGauge < -static_cast<double>(std::numeric_limits<float>::max()) ||
      storedGauge > static_cast<double>(std::numeric_limits<float>::max())) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "stored projected score gauge is invalid"};
  }
  if (storedGauge != static_cast<double>(pending.score.finalGauge)) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "stored projected score gauge does not match the attempted "
                "payload exactly"};
  }
  stored.finalGauge = static_cast<float>(storedGauge);
  storedPlayDurationSeconds = sqlite3_column_int64(stmt.get(), 21);
  if (storedPlayDurationSeconds != scorePlayDurationSeconds(pending.score)) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "stored projected score play duration does not match the "
                "attempted provenance"};
  }
  const std::optional<std::int64_t> storedAverageJudgeMicros =
      sqlite3_column_type(stmt.get(), 26) == SQLITE_INTEGER
          ? std::optional<std::int64_t>(sqlite3_column_int64(stmt.get(), 26))
          : std::nullopt;
  if (storedAverageJudgeMicros != pending.averageJudgeMicros) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "stored projected score average judge does not match the "
                "attempted payload"};
  }

  const int nextRc = sqlite3_step(stmt.get());
  if (nextRc == SQLITE_ROW) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "score attempt identity matched multiple rows"};
  }
  if (nextRc != SQLITE_DONE) {
    logSqlError("finishing projected score collision lookup", db);
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "could not finish the projected score lookup"};
  }

  std::string provenanceError;
  auto storedProvenance =
      deserializeScoreProvenance(storedProvenanceJson, provenanceError);
  if (!storedProvenance.has_value()) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "stored projected score provenance is malformed"};
  }
  const auto canonicalStoredProvenance =
      serializeValidatedScoreProvenance(*storedProvenance, provenanceError);
  if (!canonicalStoredProvenance.has_value() ||
      *canonicalStoredProvenance != storedProvenanceJson ||
      storedProvenanceJson != expectedProvenanceJson ||
      indexedRulesetVersion != storedProvenance->ruleset.version ||
      indexedEligibility != static_cast<int>(storedProvenance->eligibility)) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "stored projected score provenance is not canonical or "
                "indexed consistently"};
  }
  stored.provenance = std::move(*storedProvenance);

  if (storedAttemptId != pending.attemptId) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "stored projected score attempt identity differs"};
  }
  if (storedCreatedAt != pending.createdAt) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "stored projected score timestamp differs"};
  }
  const std::string scoreDifference =
      describeChartScoreDifference(pending.score, stored);
  if (!scoreDifference.empty()) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = scoreDifference};
  }
  return {.status = ProjectionStatus::AlreadyPresent};
}

struct ScoreChartMatch {
  std::string chartPath;
  std::string sha256;
  std::string md5;
};

ScoreChartMatch scoreChartMatchFor(const bms_parser::ChartMeta &chartMeta) {
  return {
      .chartPath = Utils::GetStoragePathUtf8RelativeToDocuments(
          chartMeta.BmsPath, "BMS/"),
      .sha256 = normalizedHash(chartMeta.SHA256),
      .md5 = normalizedHash(chartMeta.MD5),
  };
}

std::string scoreChartMatchPredicate() {
  const auto sha = normalizedSqlHash("s.chart_sha256");
  const auto md5 = normalizedSqlHash("s.chart_md5");
  const auto pathSha = "NULLIF(" + normalizedSqlHash("p.chart_sha256") + ",'')";
  const auto pathMd5 = "NULLIF(" + normalizedSqlHash("p.chart_md5") + ",'')";
  // Use indexed candidates first. Every shared hash must agree. For legacy
  // rows without a shared hash, a reused path cannot establish ownership.
  return "((" + sha + "=?1 OR " + md5 + "=?2 OR "
         "(s.chart_path IN (?3,?4,?5) AND (SELECT "
         "COUNT(DISTINCT " + pathSha + ")<=1 AND COUNT(DISTINCT " + pathMd5 + ")<=1 "
         "AND ( ?1 IS NULL OR MAX(" + pathSha + ") IS NULL OR MAX(" + pathSha + ")=?1) "
         "AND ( ?2 IS NULL OR MAX(" + pathMd5 + ") IS NULL OR MAX(" + pathMd5 + ")=?2) "
         "FROM scores p WHERE p.chart_path IN (?3,?4,?5)))) "
         "AND (?1 IS NULL OR NULLIF(" + sha + ",'') IS NULL OR " + sha + "=?1) "
         "AND (?2 IS NULL OR NULLIF(" + md5 + ",'') IS NULL OR " + md5 + "=?2))";
}

int bindScoreChartMatch(sqlite3_stmt *stmt, int bindIndex,
                        const ScoreChartMatch &match) {
  const auto bind = [&](const std::string &value) {
    if (value.empty()) sqlite3_bind_null(stmt, bindIndex++);
    else bindSqliteText(stmt, bindIndex++, value);
  };
  const std::string prefix(asobmshow::chart_sql::kStoredDocumentsBmsPrefix);
  bind(match.sha256);
  bind(match.md5);
  bind(match.chartPath);
  bind(match.chartPath.empty() ? "" : prefix + match.chartPath);
  bind(match.chartPath.starts_with(prefix) ? match.chartPath.substr(prefix.size()) : "");
  return bindIndex;
}

void loadKomboHistory(sqlite3 *db, const result_persistence::PendingChartScoreWrite &pending,
                      kombo::Play &play) {
  const auto &score = pending.score;
  // Bound eligibility to history before this attempt, including timestamp
  // ordering when a pending result is recovered after a later play.
  const auto eligibleEx = score_cache_queries::detail::scoreParticipatesInBestExpr("s");
  const auto previousClear = score_cache_queries::detail::fullComboClearRankExpr("s", {}, true);
  const std::string previousMode = "modes.ln_mode";
  const auto previousOrder = score_cache_queries::detail::bestScoreOrderKey("s", previousClear, "id");
  const std::string previousQuery =
      "WITH history AS (SELECT " + previousMode + " AS ln_mode, " + previousClear +
      " AS lamp, s.score, s.max_score, " + eligibleEx + " AS eligible_ex, "
      "ROW_NUMBER() OVER (PARTITION BY " + previousMode + ", " + eligibleEx +
      " ORDER BY " + score_cache_queries::detail::bestScoreOrderBySql(previousOrder) +
      ") AS best FROM scores s JOIN " + score_cache_queries::detail::playableLongNoteModesSql() +
      " modes ON s.ln_mode=-1 OR s.ln_mode=modes.ln_mode WHERE " + scoreChartMatchPredicate() +
      " AND (s.created_at,s.id)<(SELECT created_at,id FROM scores WHERE attempt_id=?) "
      "AND " + score_cache_queries::detail::scoreParticipatesInBestExpr("s", true) +
      ") SELECT ln_mode, " + score_cache_queries::detail::bestClearRankExpr("lamp") +
      ", 0, MAX(CASE WHEN best=1 AND eligible_ex THEN score END), "
      "MAX(CASE WHEN best=1 AND eligible_ex THEN max_score END) FROM history GROUP BY ln_mode "
      "UNION ALL SELECT n.ln_mode, " +
      score_cache_queries::detail::fullComboClearRankExpr("n", {}, true) +
      ", 1, 0, 0 FROM scores n WHERE n.attempt_id=?";
  SqliteStatementHandle previous;
  if (prepareSqliteStatement(db, previousQuery, previous) != SQLITE_OK)
    throw std::runtime_error("Could not read the previous chart record for kombo progress.");
  int previousIndex = bindScoreChartMatch(previous, 1,
      {.chartPath = score.chartPath, .sha256 = normalizedHash(score.chartSha256),
       .md5 = normalizedHash(score.chartMd5)});
  if (!bindSqliteText(previous, previousIndex++, pending.attemptId) ||
      !bindSqliteText(previous, previousIndex, pending.attemptId))
    throw std::runtime_error("Could not read the previous chart record for kombo progress.");
  ScoreRankByLongNoteMode previousRanks;
  ScoreBestByLongNoteMode previousScores;
  int effectiveLamp = -1;
  bool foundCurrent = false;
  int result;
  while ((result = sqlite3_step(previous)) == SQLITE_ROW) {
    if (sqlite3_column_int(previous, 2) != 0) {
      effectiveLamp = sqlite3_column_int(previous, 1);
      foundCurrent = true;
    } else {
      const int mode = long_note_mode::normalizeValue(sqlite3_column_int(previous, 0));
      auto &rank = previousRanks.ranks[static_cast<std::size_t>(mode)];
      rank = bestClearLamp(rank, sqlite3_column_int(previous, 1));
      if (sqlite3_column_type(previous, 3) == SQLITE_NULL) continue;
      previousScores.snapshots[static_cast<std::size_t>(mode)] = ScoreBestSnapshot{
          .score=sqlite3_column_int(previous, 3), .maxScore=sqlite3_column_int(previous, 4)};
    }
  }
  if (result != SQLITE_DONE || !foundCurrent)
    throw std::runtime_error("Could not read the previous chart record for kombo progress.");
  // Match the selector: an explicit mode record wins even when its lamp
  // is worse; absent CN/HCN records fall back to classic LN, then unknown.
  play.previousLamp = previousRanks.bestRankForMode(score.longNoteMode);
  const auto previousScore = previousScores.bestForMode(score.longNoteMode);
  play.previousScore = previousScore ? previousScore->score : 0;
  play.previousMaxScore = previousScore ? previousScore->maxScore : 0;
  play.lamp = effectiveLamp;
}

std::string courseKeyForSession(const CoursePlaySession &session) {
  std::string key = session.courseKey;
  if (key.empty()) {
    key = course_identity::makeCourseKey(session);
  }
  return key;
}

int scoreLongNoteModeForClearLampValues(int chartLongNoteMode,
                                        int totalLongNotes,
                                        int totalBackSpinNotes,
                                        int selectedLongNoteMode) {
  if (std::max(0, totalLongNotes) + std::max(0, totalBackSpinNotes) <= 0) {
    return 0;
  }
  const int forcedLongNoteMode =
      long_note_mode::normalizeValue(chartLongNoteMode);
  if (forcedLongNoteMode > 0) {
    return forcedLongNoteMode;
  }
  return long_note_mode::normalizeValue(selectedLongNoteMode);
}

void storeBestRank(ScoreRankMap &ranks, const std::string &key, int lnMode,
                   int rank) {
  if (key.empty()) {
    return;
  }
  auto it = ranks.find(key);
  if (it == ranks.end()) {
    it = ranks.emplace(key, ScoreRankByLongNoteMode{}).first;
  }
  const int mode = long_note_mode::normalizeValue(lnMode);
  if (clearLampOrder(rank) >
      clearLampOrder(it->second.ranks[static_cast<size_t>(mode)])) {
    it->second.ranks[static_cast<size_t>(mode)] = normalizeClearLamp(rank);
  }
}

void storeBestCourseRank(CourseScoreRankByLongNoteMode &ranks, int lnMode,
                         int rank) {
  if (lnMode == -1) {
    ranks.wildcardRank = bestClearLamp(ranks.wildcardRank, rank);
    return;
  }
  if (lnMode < 0 || lnMode >= static_cast<int>(ranks.ranks.size())) {
    return;
  }
  auto &stored = ranks.ranks[static_cast<std::size_t>(lnMode)];
  stored = bestClearLamp(stored, rank);
}

bool isBetterScoreSnapshot(const ScoreBestSnapshot &candidate,
                           const std::optional<ScoreBestSnapshot> &current) {
  return scoreBestSnapshotIsBetter(candidate, current);
}

void storeBestScore(ScoreBestMap &scores, const std::string &key, int lnMode,
                    const ScoreBestSnapshot &snapshot) {
  if (key.empty()) {
    return;
  }
  auto it = scores.find(key);
  if (it == scores.end()) {
    it = scores.emplace(key, ScoreBestByLongNoteMode{}).first;
  }
  const int mode = long_note_mode::normalizeValue(lnMode);
  auto &current = it->second.snapshots[static_cast<size_t>(mode)];
  if (isBetterScoreSnapshot(snapshot, current)) {
    current = snapshot;
  }
}

std::string bestClearMarkRankExpr(std::string_view alias) {
  return score_cache_queries::detail::bestClearRankExpr(
      score_cache_queries::detail::fullComboClearRankExpr(alias));
}

std::string qualifiedScoreTable(std::string_view schema,
                                std::string_view table) {
  return schema.empty() ? std::string(table)
                        : std::string(schema) + "." + std::string(table);
}

void loadBestChartRanks(sqlite3 *db, ScoreClearRankCache &cache,
                        std::string_view schema = {}) {
  const std::string query =
      "SELECT chart_sha256, ln_mode, rank FROM " +
      qualifiedScoreTable(schema, "score_sha256_clear_rank_cache");
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, query, stmt, "loading score clear ranks", logSqlErrorText)) {
    return;
  }

  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    const std::string sha256 = sqliteColumnString(stmt.get(), 0);
    const int lnMode = sqlite3_column_int(stmt.get(), 1);
    const int rank = sqlite3_column_int(stmt.get(), 2);
    storeBestRank(cache.rankBySha256, sha256, lnMode, rank);
  }
}

void loadLocalBestChartRanks(sqlite3 *db, ScoreClearRankCache &cache,
                             std::string_view schema = {}) {
  const std::string query =
      "SELECT c.chart_sha256, c.ln_mode, " + bestClearMarkRankExpr("c") +
      " FROM " + qualifiedScoreTable(schema, "scores") + " c WHERE " +
      score_cache_queries::detail::scoreParticipatesInBestExpr("c", true) +
      " AND c.score_source=" +
      std::to_string(static_cast<int>(ScoreStorageSource::LocalGameplay)) +
      " GROUP BY c.chart_sha256, c.ln_mode";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(db, query, statement,
                                    "loading local score clear ranks",
                                    logSqlErrorText)) {
    return;
  }
  while (sqlite3_step(statement.get()) == SQLITE_ROW) {
    storeBestRank(cache.rankBySha256, sqliteColumnString(statement.get(), 0),
                  sqlite3_column_int(statement.get(), 1),
                  sqlite3_column_int(statement.get(), 2));
  }
}

void loadBestChartScores(sqlite3 *db, ScoreBestCache &cache,
                         std::string_view schema = {}) {
  const std::string query =
      "SELECT b.chart_sha256, b.ln_mode, b.score, b.max_score, b.max_combo, "
      "b.combo_break, b.final_gauge, b.clear_rank, b.created_at, "
      "COALESCE(s.pgreat, 0), COALESCE(s.great, 0), COALESCE(s.good, 0), "
      "COALESCE(s.bad, 0), COALESCE(s.poor, 0), COALESCE(s.fast, 0), "
      "COALESCE(s.slow, 0), COALESCE(s.score_source, 0), "
      "COALESCE(h.play_count, 0), COALESCE(h.clear_count, 0), "
      "h.last_played, metrics.bad_points, metrics.average_judge_micros "
      "FROM " + qualifiedScoreTable(schema, "score_sha256_best_score_cache") +
      " b LEFT JOIN " + qualifiedScoreTable(schema, "scores") +
      " s ON s.id = b.score_id LEFT JOIN (SELECT lower(trim(p.chart_sha256)) "
      "AS chart_sha256, modes.ln_mode, COUNT(*) AS play_count, "
      "SUM(CASE WHEN p.clear_type >= " +
      std::to_string(kClearTypeLightAssistedEasyClearRank) +
      " THEN 1 ELSE 0 END) AS clear_count, "
      "CAST(strftime('%s', MAX(p.created_at)) AS INTEGER) AS last_played "
      "FROM " + qualifiedScoreTable(schema, "scores") + " p JOIN " +
      score_cache_queries::detail::playableLongNoteModesSql() +
      " modes ON p.ln_mode = -1 OR p.ln_mode = modes.ln_mode WHERE "
      "p.score_source = " +
      std::to_string(static_cast<int>(ScoreStorageSource::LocalGameplay)) +
      " GROUP BY lower(trim(p.chart_sha256)), modes.ln_mode) h ON "
      "h.chart_sha256 = b.chart_sha256 AND h.ln_mode = b.ln_mode LEFT JOIN "
      "(SELECT lower(trim(m.chart_sha256)) AS chart_sha256, modes.ln_mode, "
      "MIN(m.bad_points) AS bad_points, MIN(m.average_judge_micros) AS "
      "average_judge_micros FROM " +
      qualifiedScoreTable(schema, "scores") + " m JOIN " +
      score_cache_queries::detail::playableLongNoteModesSql() +
      " modes ON m.ln_mode = -1 OR m.ln_mode = modes.ln_mode WHERE " +
      score_cache_queries::detail::scoreParticipatesInBestExpr("m") +
      " GROUP BY lower(trim(m.chart_sha256)), modes.ln_mode) metrics ON "
      "metrics.chart_sha256 = b.chart_sha256 AND metrics.ln_mode = b.ln_mode";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, query, stmt, "loading score best scores", logSqlErrorText)) {
    return;
  }

  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    const std::string sha256 = sqliteColumnString(stmt.get(), 0);
    const int lnMode = sqlite3_column_int(stmt.get(), 1);
    ScoreBestSnapshot snapshot;
    snapshot.score = sqlite3_column_int(stmt.get(), 2);
    snapshot.maxScore = sqlite3_column_int(stmt.get(), 3);
    snapshot.maxCombo = sqlite3_column_int(stmt.get(), 4);
    snapshot.comboBreak = sqlite3_column_int(stmt.get(), 5);
    snapshot.finalGauge =
        static_cast<float>(sqlite3_column_double(stmt.get(), 6));
    snapshot.clearType = normalizeClearLamp(sqlite3_column_int(stmt.get(), 7));
    snapshot.createdAt = sqliteColumnString(stmt.get(), 8);
    for (int index = 0; index < 5; ++index) {
      snapshot.judgementCounts[static_cast<std::size_t>(index)] =
          sqlite3_column_int(stmt.get(), 9 + index);
    }
    snapshot.fast = sqlite3_column_int(stmt.get(), 14);
    snapshot.slow = sqlite3_column_int(stmt.get(), 15);
    snapshot.source = sqlite3_column_int(stmt.get(), 16) ==
                              static_cast<int>(ScoreStorageSource::ImportedIr)
                          ? ScoreBestSource::ImportedIr
                          : ScoreBestSource::Local;
    snapshot.playCount = sqlite3_column_int(stmt.get(), 17);
    snapshot.clearCount = sqlite3_column_int(stmt.get(), 18);
    if (sqlite3_column_type(stmt.get(), 19) == SQLITE_INTEGER) {
      snapshot.lastPlayedUnixSeconds =
          static_cast<std::int64_t>(sqlite3_column_int64(stmt.get(), 19));
    }
    if (sqlite3_column_type(stmt.get(), 20) == SQLITE_INTEGER) {
      snapshot.badPoints = sqlite3_column_int(stmt.get(), 20);
    }
    if (sqlite3_column_type(stmt.get(), 21) == SQLITE_INTEGER) {
      snapshot.averageJudgeMicros = sqlite3_column_int64(stmt.get(), 21);
    }
    storeBestScore(cache.scoreBySha256, sha256, lnMode, snapshot);
  }
}

void loadBestCourseRanks(sqlite3 *db, ScoreClearRankCache &cache,
                         std::string_view schema = {}) {
  const std::string eligible =
      score_cache_queries::detail::scoreParticipatesInBestExpr("c", true);
  const std::string query =
      "SELECT COALESCE(course_key, ''), COALESCE(course_id, 0), ln_mode, " +
      score_cache_queries::detail::bestClearRankExpr(
          score_cache_queries::detail::courseClearRankExpr("c")) + " FROM " +
      qualifiedScoreTable(schema, "course_scores") + " c WHERE " + eligible +
      " GROUP BY COALESCE(course_key, ''), COALESCE(course_id, 0), ln_mode";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "loading course score clear ranks",
                                    logSqlErrorText)) {
    return;
  }

  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    const std::string courseKey = sqliteColumnString(stmt.get(), 0);
    const int courseId = sqlite3_column_int(stmt.get(), 1);
    const int lnMode = sqlite3_column_int(stmt.get(), 2);
    const int rank = sqlite3_column_int(stmt.get(), 3);
    if (!courseKey.empty()) {
      storeBestCourseRank(cache.rankByCourseKey[courseKey], lnMode, rank);
    } else if (courseId > 0) {
      storeBestCourseRank(cache.rankByLegacyCourseId[courseId], lnMode, rank);
    }
  }
}

} // namespace

score_repository_detail::ScoreWriteOutcome
score_repository_detail::InsertScoreWriteOnConnection(
    sqlite3 *database, const result_persistence::ChartScoreWrite &score,
    std::optional<std::string_view> attemptId,
    std::optional<std::string_view> createdAt,
    const std::string &provenanceJson, const ScoreStorageMetadata &storage) {
  return insertScoreWriteOnConnectionImpl(database, score, attemptId, createdAt,
                                          provenanceJson, storage);
}

std::size_t
TransparentStringHash::operator()(std::string_view value) const noexcept {
  return std::hash<std::string_view>{}(value);
}

std::optional<int> ScoreRankByLongNoteMode::fallbackModeFor(int lnMode) const {
  const int mode = long_note_mode::normalizeValue(lnMode);
  // Even FAILED belongs to the requested mode. Only an absent row can fall back.
  if (mode == long_note_mode::kUnknownValue || ranks[mode] != kNoClearTypeRank)
    return {};
  if (ranks[long_note_mode::kLnValue] != kNoClearTypeRank)
    return long_note_mode::kLnValue;
  if (ranks[long_note_mode::kUnknownValue] != kNoClearTypeRank)
    return long_note_mode::kUnknownValue;
  return {};
}

int ScoreRankByLongNoteMode::bestRankForMode(int lnMode) const {
  return ranks[fallbackModeFor(lnMode).value_or(long_note_mode::normalizeValue(lnMode))];
}

int CourseScoreRankByLongNoteMode::bestRankForMode(int lnMode) const {
  const int mode = long_note_mode::normalizeValue(lnMode);
  return bestClearLamp(ranks[static_cast<std::size_t>(mode)], wildcardRank);
}

std::optional<ScoreBestSnapshot>
ScoreBestByLongNoteMode::bestForMode(int lnMode) const {
  const int mode = long_note_mode::normalizeValue(lnMode);
  const auto &snapshot = snapshots[static_cast<size_t>(mode)];
  if (snapshot.has_value() || mode != 1) {
    return snapshot;
  }
  return snapshots[0];
}

int scoreLongNoteModeForClearLamp(const bms_parser::ChartMeta &chartMeta,
                                  int selectedLongNoteMode) {
  return scoreLongNoteModeForClearLampValues(
      chartMeta.LnMode, chartMeta.TotalLongNotes, chartMeta.TotalBackSpinNotes,
      selectedLongNoteMode);
}

int scoreLongNoteModeForClearLamp(int chartLongNoteMode, int totalLongNotes,
                                  int totalBackSpinNotes,
                                  int selectedLongNoteMode) {
  return scoreLongNoteModeForClearLampValues(chartLongNoteMode, totalLongNotes,
                                             totalBackSpinNotes,
                                             selectedLongNoteMode);
}

std::optional<int> ScoreClearRankCache::fallbackModeFor(
    const bms_parser::ChartMeta &chartMeta, int selectedLongNoteMode) const {
  const auto it = rankBySha256.find(normalizedHash(chartMeta.SHA256));
  if (it == rankBySha256.end()) return {};
  return it->second.fallbackModeFor(
      scoreLongNoteModeForClearLamp(chartMeta, selectedLongNoteMode));
}

int ScoreClearRankCache::bestRankFor(const bms_parser::ChartMeta &chartMeta,
                                     int selectedLongNoteMode) const {
  const int longNoteMode =
      scoreLongNoteModeForClearLamp(chartMeta, selectedLongNoteMode);
  return bestRankForStoredKey(normalizedHash(chartMeta.SHA256), longNoteMode);
}

int ScoreClearRankCache::bestRankForHash(const std::string &sha256,
                                         int longNoteMode) const {
  const std::string normalizedSha = normalizedHash(sha256);
  return bestRankForStoredKey(normalizedSha, longNoteMode);
}

int ScoreClearRankCache::bestRankForStoredKey(std::string_view sha256,
                                              int longNoteMode) const {
  const auto shaIt = rankBySha256.find(sha256);
  return shaIt == rankBySha256.end()
             ? kNoClearTypeRank
             : shaIt->second.bestRankForMode(longNoteMode);
}

int ScoreClearRankCache::bestCourseRankFor(std::string_view courseKey,
                                           int legacyCourseId,
                                           int lnMode) const {
  int rank = kNoClearTypeRank;
  if (!courseKey.empty()) {
    const auto keyIt = rankByCourseKey.find(courseKey);
    if (keyIt != rankByCourseKey.end()) {
      rank = keyIt->second.bestRankForMode(lnMode);
    }
  }
  if (legacyCourseId > 0) {
    const auto idIt = rankByLegacyCourseId.find(legacyCourseId);
    if (idIt != rankByLegacyCourseId.end()) {
      rank = bestClearLamp(rank, idIt->second.bestRankForMode(lnMode));
    }
  }
  return rank;
}

std::optional<ScoreBestSnapshot>
ScoreBestCache::bestFor(const bms_parser::ChartMeta &chartMeta,
                        int selectedLongNoteMode) const {
  const int longNoteMode =
      scoreLongNoteModeForClearLamp(chartMeta, selectedLongNoteMode);
  return bestForStoredKey(normalizedHash(chartMeta.SHA256), longNoteMode);
}

std::optional<ScoreBestSnapshot>
ScoreBestCache::bestForHash(const std::string &sha256, int longNoteMode) const {
  const std::string normalizedSha = normalizedHash(sha256);
  return bestForStoredKey(normalizedSha, longNoteMode);
}

std::optional<ScoreBestSnapshot>
ScoreBestCache::bestForStoredKey(std::string_view sha256,
                                 int longNoteMode) const {
  const auto shaIt = scoreBySha256.find(sha256);
  return shaIt == scoreBySha256.end() ? std::nullopt
             : shaIt->second.bestForMode(longNoteMode);
}
bool score_repository_detail::InsertCourseScoreOnConnection(
    sqlite3 *db, const CoursePlaySession &session, const RhythmState &state,
    int completedCharts, int totalCharts, const ScoreProvenance &provenance,
    const std::string &provenanceJson) {
  const std::string courseKey = courseKeyForSession(session);
  if (courseKey.empty()) {
    SDL_Log("Refusing to save course score without a durable course key");
    return false;
  }
  const char *query =
      "INSERT INTO course_scores ("
      "course_id, course_key, ln_mode, course_name, course_group_name, "
      "constraint_json,"
      "gauge_type, gauge_profile, gauge_auto_shift, play_option, assist_option,"
      "completed_charts, total_charts,"
      "score, max_score, max_combo, combo_break,"
      "pgreat, great, good, bad, poor, kpoor, fast, slow, final_gauge,"
      "clear_type, ruleset_version, eligibility, provenance_json"
      ") VALUES ("
      "@course_id, @course_key, @ln_mode, @course_name, @course_group_name,"
      "@constraint_json, @gauge_type, @gauge_profile, @gauge_auto_shift,"
      "@play_option, @assist_option, @completed_charts, @total_charts,"
      "@score, @max_score, @max_combo, @combo_break,"
      "@pgreat, @great, @good, @bad, @poor, @kpoor, @fast, @slow,"
      "@final_gauge, @clear_type, @ruleset_version, @eligibility,"
      "@provenance_json"
      ")";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, query, stmt, "preparing course score insert", logSqlErrorText)) {
    return false;
  }

  int courseTotalNotes = 0;
  int courseMaximumScore = 0;
  for (const auto &entry : session.entries) {
    const int stageNotes = std::max(0, entry.meta.TotalNotes);
    const auto stageMaximum =
        result_contract::maximumScoreForNotes(stageNotes);
    if (!stageMaximum ||
        courseTotalNotes > std::numeric_limits<int>::max() - stageNotes ||
        courseMaximumScore >
            std::numeric_limits<int>::max() - *stageMaximum) {
      SDL_Log("Refusing to save course score with an invalid note count");
      return false;
    }
    courseTotalNotes += stageNotes;
    courseMaximumScore += *stageMaximum;
  }

  int bindIndex = 1;
  sqlite3_bind_int(stmt.get(), bindIndex++, session.courseId);
  bindSqliteText(stmt.get(), bindIndex++, courseKey);
  sqlite3_bind_int(stmt.get(), bindIndex++,
                   long_note_mode::normalizeValue(session.longNoteMode));
  bindSqliteText(stmt.get(), bindIndex++, session.courseName);
  bindSqliteText(stmt.get(), bindIndex++, session.courseGroupName);
  bindSqliteText(stmt.get(), bindIndex++, session.constraintJson);
  sqlite3_bind_int(stmt.get(), bindIndex++, gaugeTypeIndex(session.gaugeType));
  sqlite3_bind_int(stmt.get(), bindIndex++,
                   static_cast<int>(session.gaugeProfile));
  sqlite3_bind_int(stmt.get(), bindIndex++,
                   gaugeAutoShiftModeValue(session.gaugeAutoShift));
  bindSqliteText(stmt.get(), bindIndex++,
                 session.playOption.value_or(session.requestedPlayOption));
  bindSqliteText(stmt.get(), bindIndex++, session.assistOption);
  sqlite3_bind_int(stmt.get(), bindIndex++, completedCharts);
  sqlite3_bind_int(stmt.get(), bindIndex++, totalCharts);
  sqlite3_bind_int(stmt.get(), bindIndex++, state.getScore());
  sqlite3_bind_int(stmt.get(), bindIndex++, courseMaximumScore);
  sqlite3_bind_int(stmt.get(), bindIndex++, state.maxCombo);
  sqlite3_bind_int(stmt.get(), bindIndex++, state.comboBreak);
  sqlite3_bind_int(stmt.get(), bindIndex++, judgeCount(state, PGreat));
  sqlite3_bind_int(stmt.get(), bindIndex++, judgeCount(state, Great));
  sqlite3_bind_int(stmt.get(), bindIndex++, judgeCount(state, Good));
  sqlite3_bind_int(stmt.get(), bindIndex++, judgeCount(state, Bad));
  sqlite3_bind_int(stmt.get(), bindIndex++, judgeCount(state, Poor));
  sqlite3_bind_int(stmt.get(), bindIndex++, judgeCount(state, Kpoor));
  sqlite3_bind_int(stmt.get(), bindIndex++, state.fastCount);
  sqlite3_bind_int(stmt.get(), bindIndex++, state.slowCount);
  sqlite3_bind_double(stmt.get(), bindIndex++, state.currentGauge);
  int clearRank = state.getClearTypeRank();
  const bool fullCombo = completedCharts == totalCharts && totalCharts > 0 &&
                         state.currentGauge > 0.0f && state.comboBreak == 0 &&
                         state.maxCombo >= courseTotalNotes;
  clearRank = fullCombo ? state.completedClearTypeRank(courseTotalNotes, provenance.playback)
                        : clear_policy::capRankForPlayback(clearRank, provenance.playback);
  sqlite3_bind_int(stmt.get(), bindIndex++, normalizeClearLamp(clearRank));
  sqlite3_bind_int(stmt.get(), bindIndex++, provenance.ruleset.version);
  sqlite3_bind_int(stmt.get(), bindIndex++,
                   static_cast<int>(provenance.eligibility));
  bindSqliteText(stmt.get(), bindIndex++, provenanceJson);

  int rc = sqlite3_step(stmt.get());
  if (rc != SQLITE_DONE) {
    logSqlError("saving course score", db);
    return false;
  }
  return true;
}

bool ScoreRepository::SaveScore(const bms_parser::ChartMeta &chartMeta,
                              const RhythmState &state,
                              const ScoreProvenance &provenance) {
  profile_database_activity::WriteGuard writeGuard;
  const result_persistence::ChartScoreWrite score =
      result_persistence::captureChartScoreWrite(
          chartMeta, state, provenance,
          scoreLongNoteModeForClearLamp(chartMeta));
  std::string provenanceJson;
  if (!serializeProvenanceForWrite(score.provenance, "score", provenanceJson)) {
    return false;
  }

  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return false;
  }
  sqlite3 *db = impl_->sessionDatabase;

  std::string transactionError;
  SqliteTransactionHandle transaction(db, "BEGIN IMMEDIATE", transactionError);
  if (!transaction.active()) return false;
  const bool result =
      score_repository_detail::InsertScoreWriteOnConnection(
          db, score, std::nullopt, std::nullopt, provenanceJson)
          .status == score_repository_detail::ScoreWriteStatus::Inserted &&
      chart_goals::updateGaugeSummary(db, score, state.gaugeEvidence);
  if (result) {
    score_repository_detail::RecordChartGoalAchievementsOnConnection(db, score.chartSha256);
    if (!transaction.commit(transactionError)) return false;
    gScoreRevision.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

result_persistence::ProjectionOutcome ScoreRepository::SaveProjectedScore(
    const result_persistence::PendingChartScoreWrite &pending) {
  using result_persistence::ProjectionOutcome;
  using result_persistence::ProjectionStatus;

  profile_database_activity::WriteGuard writeGuard;
  if (!uuid::isCanonicalLowerV4(pending.attemptId) ||
      !pending.hasExactlyOneOwner() || !pending.gaugeEvidence.valid(pending.score.maxScore / 2)) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "score projection attempt or owner identity is invalid"};
  }
  if (pending.createdAt.empty()) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "score projection timestamp is empty"};
  }
  if (!result_persistence::hasProjectableChartIdentity(pending.score)) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = "score projection chart identity is not projectable"};
  }

  std::string provenanceError;
  const auto provenanceJson = serializeValidatedScoreProvenance(
      pending.score.provenance, provenanceError);
  if (!provenanceJson.has_value()) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "score projection provenance is invalid: " + provenanceError};
  }

  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "score storage is unavailable"};
  }
  sqlite3 *db = impl_->sessionDatabase;

  std::string transactionError;
  SqliteTransactionHandle transaction(db, "BEGIN IMMEDIATE", transactionError);
  if (!transaction.active())
    return {.status = ProjectionStatus::StorageFailure, .diagnostic = transactionError};

  folder_goals::PlaySnapshot folderGoalsBefore;
  try { folderGoalsBefore=impl_->folderGoalsBeforePlay(pending.score.chartSha256); }
  catch (const std::exception &error) {
    return {.status=ProjectionStatus::StorageFailure,.diagnostic=error.what()};
  }

  const score_repository_detail::ScoreWriteOutcome inserted =
      score_repository_detail::InsertScoreWriteOnConnection(
          db, pending.score, pending.attemptId, pending.createdAt,
          *provenanceJson,
          {.averageJudgeMicros = pending.averageJudgeMicros});
  if (inserted.status == score_repository_detail::ScoreWriteStatus::Inserted) {
    if (!chart_goals::updateGaugeSummary(db, pending.score, pending.gaugeEvidence))
      return {.status = ProjectionStatus::StorageFailure, .diagnostic = "could not update gauge recommendations"};
    kombo::PlayProgress komboProgress;
    std::vector<chart_goals::Goal> goalAchievements;
    std::vector<folder_goals::Goal> folderAchievements;
    try {
      const auto &score = pending.score;
      goalAchievements = score_repository_detail::RecordChartGoalAchievementsOnConnection(
          db, score.chartSha256, pending.createdAt, pending.attemptId, true);
      folderAchievements=impl_->folderGoalsAfterPlay(folderGoalsBefore,pending.createdAt);
      std::vector<std::string> achievedGoals;
      for (const auto &goal:folderAchievements)
        achievedGoals.push_back("folder:"+folder_goals::key(goal)+":"+std::to_string(goal.setAt)+":"+std::to_string(goal.revision)+":"+pending.attemptId);
      for (const auto &goal : goalAchievements)
        achievedGoals.push_back(goal.chart.SHA256 + ":" + std::to_string(goal.longNoteMode) + ":" +
            std::to_string(goal.id) + ":" + pending.attemptId);
      static thread_local std::mt19937 random(std::random_device{}());
      kombo::recordSavedPlay(db, impl_->chartDatabasePath,
          {.chart = score.chartSha256, .score = score.score, .maxScore = score.maxScore,
           .manual = !score.provenance.autoPlay && !score.provenance.practice,
           .achievedGoals = std::move(achievedGoals)},
          score.chartMd5, pending.createdAt, random(), &komboProgress,
          [&](kombo::Play &play) { loadKomboHistory(db, pending, play); });
      komboProgress.attemptId = pending.attemptId;
    } catch (const std::exception &error) {
      return {.status = ProjectionStatus::StorageFailure, .diagnostic = error.what()};
    }
    if (!transaction.commit(transactionError))
      return {.status = ProjectionStatus::StorageFailure, .diagnostic = transactionError};
    impl_->chartGoalAchievementAttempt = pending.attemptId;
    impl_->chartGoalAchievements = std::move(goalAchievements);
    impl_->folderGoalAchievementAttempt=pending.attemptId;
    impl_->folderGoalAchievements=std::move(folderAchievements);
    impl_->komboProgress.reset();
    if (!komboProgress.assignments.empty()) impl_->komboProgress = std::move(komboProgress);
    gScoreRevision.fetch_add(1, std::memory_order_relaxed);
    return {.status = ProjectionStatus::Inserted};
  }
  if (inserted.status ==
      score_repository_detail::ScoreWriteStatus::AttemptIdentityCollision) {
    return classifyProjectedScoreCollision(db, pending, *provenanceJson);
  }
  return {.status = ProjectionStatus::StorageFailure,
          .diagnostic = inserted.diagnostic};
}

namespace {

struct CourseScoreProjection {
  std::optional<int> badPoints = 0;
  int comboBreak = 0;
  int pGreat = 0;
  int great = 0;
  int good = 0;
  int bad = 0;
  int poor = 0;
  int kPoor = 0;
  int fast = 0;
  int slow = 0;
  std::string provenanceJson;
};

bool checkedAddCourseFact(int &aggregate, int value) noexcept {
  if (value < 0 || aggregate > std::numeric_limits<int>::max() - value) {
    return false;
  }
  aggregate += value;
  return true;
}

std::optional<CourseScoreProjection> makeCourseScoreProjection(
    const result_persistence::PendingCourseScoreWrite &pending,
    std::string &diagnostic) {
  if (!uuid::isCanonicalLowerV4(pending.attemptId) ||
      pending.attemptId != pending.result.attemptId ||
      pending.modernResultId <= 0 || pending.createdAt.empty() ||
      pending.result.resultId != 0 ||
      !result_persistence::validateModernCourseResult(pending.result,
                                                      diagnostic)) {
    if (diagnostic.empty()) {
      diagnostic = "course score projection identity or result is invalid";
    }
    return std::nullopt;
  }

  CourseScoreProjection projection;
  for (const auto &stage : pending.result.stages) {
    const auto &score = stage.score;
    if (!score.badPoints) {
      projection.badPoints.reset();
    } else if (projection.badPoints &&
               !checkedAddCourseFact(*projection.badPoints, *score.badPoints)) {
      diagnostic = "course BP aggregate overflows";
      return std::nullopt;
    }
    if (!checkedAddCourseFact(projection.comboBreak, score.comboBreak) ||
        !checkedAddCourseFact(projection.pGreat, score.pGreat) ||
        !checkedAddCourseFact(projection.great, score.great) ||
        !checkedAddCourseFact(projection.good, score.good) ||
        !checkedAddCourseFact(projection.bad, score.bad) ||
        !checkedAddCourseFact(projection.poor, score.poor) ||
        !checkedAddCourseFact(projection.kPoor, score.kPoor) ||
        !checkedAddCourseFact(projection.fast, score.fast) ||
        !checkedAddCourseFact(projection.slow, score.slow)) {
      diagnostic = "course score projection aggregate overflows";
      return std::nullopt;
    }
  }
  if (projection.badPoints) {
    // MusicResult adds every unattempted future chart's notes after a failed
    // course stage. Completed stage BP already includes its own remainder.
    for (std::size_t index = pending.result.stages.size();
         index < pending.result.entryFacts.size(); ++index) {
      if (!checkedAddCourseFact(*projection.badPoints,
                                pending.result.entryFacts[index].totalNotes)) {
        diagnostic = "course BP remainder overflows";
        return std::nullopt;
      }
    }
  }
  const auto provenanceJson =
      serializeValidatedScoreProvenance(pending.result.provenance, diagnostic);
  if (!provenanceJson) {
    diagnostic = "course score projection provenance is invalid: " + diagnostic;
    return std::nullopt;
  }
  projection.provenanceJson = *provenanceJson;
  return projection;
}

bool bindProjectedCourseScore(
    sqlite3_stmt *statement,
    const result_persistence::PendingCourseScoreWrite &pending,
    const CourseScoreProjection &projection) {
  bool bound = true;
  int index = 1;
  const auto text = [&](std::string_view value) {
    bound = bindSqliteTextView(statement, index++, value) && bound;
  };
  const auto integer = [&](int value) {
    bound = sqlite3_bind_int(statement, index++, value) == SQLITE_OK && bound;
  };

  const auto &result = pending.result;
  integer(result.legacyCourseId);
  text(result.courseKey);
  integer(result.longNoteMode);
  text(result.courseName);
  text(result.courseGroupName);
  text(result.constraintJson);
  integer(gaugeTypeIndex(result.initialGaugeType));
  integer(static_cast<int>(result.gaugeProfile));
  integer(gaugeAutoShiftModeValue(result.gaugeAutoShift));
  text(result.requestedPlayOption);
  text(result.assistOption);
  integer(result.completedCharts);
  integer(result.totalCharts);
  integer(result.finalScore);
  integer(result.maxScore);
  integer(result.maxCombo);
  integer(projection.comboBreak);
  integer(projection.pGreat);
  integer(projection.great);
  integer(projection.good);
  integer(projection.bad);
  integer(projection.poor);
  integer(projection.kPoor);
  integer(projection.fast);
  integer(projection.slow);
  bound =
      sqlite3_bind_double(statement, index++, result.finalGauge) == SQLITE_OK &&
      bound;
  integer(normalizeClearLamp(result.clearType));
  integer(result.provenance.ruleset.version);
  integer(static_cast<int>(result.provenance.eligibility));
  text(projection.provenanceJson);
  text(pending.attemptId);
  integer(pending.modernResultId);
  text(result.resultFingerprint);
  text(pending.createdAt);
  bound = bound && (projection.badPoints
      ? sqlite3_bind_int(statement, index++, *projection.badPoints)
      : sqlite3_bind_null(statement, index++)) == SQLITE_OK;
  return bound && index == 36;
}

bool projectedCourseColumnMatchesText(sqlite3_stmt *statement, int column,
                                      std::string_view expected) {
  return sqlite3_column_type(statement, column) == SQLITE_TEXT &&
         sqliteColumnString(statement, column) == expected;
}

bool projectedCourseColumnMatchesInt(sqlite3_stmt *statement, int column,
                                     int expected) {
  return sqlite3_column_type(statement, column) == SQLITE_INTEGER &&
         sqlite3_column_int64(statement, column) == expected;
}

result_persistence::ProjectionOutcome classifyProjectedCourseScoreCollision(
    sqlite3 *db, const result_persistence::PendingCourseScoreWrite &pending,
    const CourseScoreProjection &projection) {
  using result_persistence::ProjectionOutcome;
  using result_persistence::ProjectionStatus;

  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          db,
          "SELECT course_id, course_key, ln_mode, course_name, "
          "course_group_name, constraint_json, gauge_type, gauge_profile, "
          "gauge_auto_shift, play_option, assist_option, completed_charts, "
          "total_charts, score, max_score, max_combo, combo_break, pgreat, "
          "great, good, bad, poor, kpoor, fast, slow, final_gauge, clear_type, "
          "ruleset_version, eligibility, provenance_json, attempt_id, "
          "modern_result_id, result_fingerprint, created_at, bad_points FROM "
          "course_scores WHERE attempt_id = ?",
          statement, "preparing projected course score collision lookup",
          logSqlErrorText) ||
      !bindSqliteText(statement.get(), 1, pending.attemptId)) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic =
                "could not query the projected course score collision"};
  }
  int rc = sqlite3_step(statement.get());
  if (rc == SQLITE_DONE) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "course score owner identity is already used by another "
                "attempt"};
  }
  if (rc != SQLITE_ROW) {
    logSqlError("reading projected course score collision", db);
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic =
                "could not read the projected course score collision"};
  }

  const auto &result = pending.result;
  const bool matches =
      projectedCourseColumnMatchesInt(statement.get(), 0,
                                      result.legacyCourseId) &&
      projectedCourseColumnMatchesText(statement.get(), 1, result.courseKey) &&
      projectedCourseColumnMatchesInt(statement.get(), 2,
                                      result.longNoteMode) &&
      projectedCourseColumnMatchesText(statement.get(), 3, result.courseName) &&
      projectedCourseColumnMatchesText(statement.get(), 4,
                                       result.courseGroupName) &&
      projectedCourseColumnMatchesText(statement.get(), 5,
                                       result.constraintJson) &&
      projectedCourseColumnMatchesInt(
          statement.get(), 6, gaugeTypeIndex(result.initialGaugeType)) &&
      projectedCourseColumnMatchesInt(statement.get(), 7,
                                      static_cast<int>(result.gaugeProfile)) &&
      projectedCourseColumnMatchesInt(
          statement.get(), 8, gaugeAutoShiftModeValue(result.gaugeAutoShift)) &&
      projectedCourseColumnMatchesText(statement.get(), 9,
                                       result.requestedPlayOption) &&
      projectedCourseColumnMatchesText(statement.get(), 10,
                                       result.assistOption) &&
      projectedCourseColumnMatchesInt(statement.get(), 11,
                                      result.completedCharts) &&
      projectedCourseColumnMatchesInt(statement.get(), 12,
                                      result.totalCharts) &&
      projectedCourseColumnMatchesInt(statement.get(), 13, result.finalScore) &&
      projectedCourseColumnMatchesInt(statement.get(), 14, result.maxScore) &&
      projectedCourseColumnMatchesInt(statement.get(), 15, result.maxCombo) &&
      projectedCourseColumnMatchesInt(statement.get(), 16,
                                      projection.comboBreak) &&
      projectedCourseColumnMatchesInt(statement.get(), 17, projection.pGreat) &&
      projectedCourseColumnMatchesInt(statement.get(), 18, projection.great) &&
      projectedCourseColumnMatchesInt(statement.get(), 19, projection.good) &&
      projectedCourseColumnMatchesInt(statement.get(), 20, projection.bad) &&
      projectedCourseColumnMatchesInt(statement.get(), 21, projection.poor) &&
      projectedCourseColumnMatchesInt(statement.get(), 22, projection.kPoor) &&
      projectedCourseColumnMatchesInt(statement.get(), 23, projection.fast) &&
      projectedCourseColumnMatchesInt(statement.get(), 24, projection.slow) &&
      sqlite3_column_type(statement.get(), 25) == SQLITE_FLOAT &&
      sqlite3_column_double(statement.get(), 25) ==
          static_cast<double>(result.finalGauge) &&
      (projectedCourseColumnMatchesInt(statement.get(), 26,
                                       normalizeClearLamp(result.clearType)) ||
       (normalizeClearLamp(result.clearType) == kClearTypeLightAssistedEasyClearRank &&
        projectedCourseColumnMatchesInt(statement.get(), 26, 150))) &&
      projectedCourseColumnMatchesInt(statement.get(), 27,
                                      result.provenance.ruleset.version) &&
      projectedCourseColumnMatchesInt(
          statement.get(), 28,
          static_cast<int>(result.provenance.eligibility)) &&
      projectedCourseColumnMatchesText(statement.get(), 29,
                                       projection.provenanceJson) &&
      projectedCourseColumnMatchesText(statement.get(), 30,
                                       pending.attemptId) &&
      projectedCourseColumnMatchesInt(statement.get(), 31,
                                      pending.modernResultId) &&
      projectedCourseColumnMatchesText(statement.get(), 32,
                                       result.resultFingerprint) &&
      projectedCourseColumnMatchesText(statement.get(), 33, pending.createdAt) &&
      (projection.badPoints
           ? projectedCourseColumnMatchesInt(statement.get(), 34, *projection.badPoints)
           : sqlite3_column_type(statement.get(), 34) == SQLITE_NULL);
  rc = sqlite3_step(statement.get());
  if (rc == SQLITE_ROW) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic =
                "course score attempt identity matched multiple rows"};
  }
  if (rc != SQLITE_DONE) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "could not finish the projected course score lookup"};
  }
  return matches
             ? ProjectionOutcome{.status = ProjectionStatus::AlreadyPresent}
             : ProjectionOutcome{
                   .status = ProjectionStatus::IntegrityConflict,
                   .diagnostic =
                       "stored course score differs from its modern result"};
}

} // namespace

result_persistence::ProjectionOutcome ScoreRepository::SaveProjectedCourseScore(
    const result_persistence::PendingCourseScoreWrite &pending) {
  using result_persistence::ProjectionOutcome;
  using result_persistence::ProjectionStatus;

  profile_database_activity::WriteGuard writeGuard;
  std::string diagnostic;
  const auto projection = makeCourseScoreProjection(pending, diagnostic);
  if (!projection) {
    return {.status = ProjectionStatus::IntegrityConflict,
            .diagnostic = std::move(diagnostic)};
  }

  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "course score storage is unavailable"};
  }
  sqlite3 *db = impl_->sessionDatabase;
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          db,
          "INSERT INTO course_scores (course_id, course_key, ln_mode, "
          "course_name, course_group_name, constraint_json, gauge_type, "
          "gauge_profile, gauge_auto_shift, play_option, assist_option, "
          "completed_charts, total_charts, score, max_score, max_combo, "
          "combo_break, pgreat, great, good, bad, poor, kpoor, fast, slow, "
          "final_gauge, clear_type, ruleset_version, eligibility, "
          "provenance_json, attempt_id, modern_result_id, result_fingerprint, "
          "created_at, bad_points) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, "
          "?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
          statement, "preparing projected course score insert",
          logSqlErrorText) ||
      !bindProjectedCourseScore(statement.get(), pending, *projection)) {
    return {.status = ProjectionStatus::StorageFailure,
            .diagnostic = "could not prepare the course score projection"};
  }
  const int rc = sqlite3_step(statement.get());
  const int extendedError = sqlite3_extended_errcode(db);
  const std::string error = sqliteDatabaseError(db);
  statement.reset();
  if (rc == SQLITE_DONE) {
    gScoreRevision.fetch_add(1, std::memory_order_relaxed);
    return {.status = ProjectionStatus::Inserted};
  }
  if (extendedError == SQLITE_CONSTRAINT_UNIQUE ||
      extendedError == SQLITE_CONSTRAINT_PRIMARYKEY) {
    return classifyProjectedCourseScoreCollision(db, pending, *projection);
  }
  logSqlErrorText("saving projected course score", error);
  return {.status = ProjectionStatus::StorageFailure,
          .diagnostic = "could not save the projected course score: " + error};
}

bool ScoreRepository::SaveCourseScore(const CoursePlaySession &session,
                                    const RhythmState &state,
                                    int completedCharts, int totalCharts,
                                    const ScoreProvenance &provenance) {
  profile_database_activity::WriteGuard writeGuard;
  if (courseKeyForSession(session).empty()) {
    SDL_Log("Refusing to save course score without a durable course key");
    return false;
  }
  std::lock_guard lock(impl_->sessionMutex);
  std::string provenanceJson;
  if (!serializeProvenanceForWrite(provenance, "course score",
                                   provenanceJson)) {
    return false;
  }

  if (!EnsureSessionDatabaseLocked()) {
    return false;
  }
  sqlite3 *db = impl_->sessionDatabase;

  const bool result = score_repository_detail::InsertCourseScoreOnConnection(
      db, session, state, completedCharts, totalCharts, provenance,
      provenanceJson);
  if (result) {
    gScoreRevision.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

std::optional<ScoreBestSnapshot> ScoreRepository::LoadBestScore(
    const bms_parser::ChartMeta &chartMeta,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &excludeAttemptId,
    int selectedLongNoteMode,
    const std::optional<std::string> &beforeAttemptId, bool includeImported) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return std::nullopt;
  }
  return score_repository_detail::LoadBestScoreOnConnection(
      impl_->sessionDatabase, chartMeta, beforeCreatedAt, excludeAttemptId,
      selectedLongNoteMode, nullptr, beforeAttemptId, includeImported);
}

std::optional<ChartScoreHistorySnapshot>
ScoreRepository::LoadChartScoreHistory(
    const bms_parser::ChartMeta &chartMeta, int selectedLongNoteMode) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return std::nullopt;
  }
  return score_repository_detail::LoadChartScoreHistoryOnConnection(
      impl_->sessionDatabase, chartMeta, selectedLongNoteMode);
}

PlayerScoreHistorySnapshot ScoreRepository::LoadPlayerScoreHistory() {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {};
  }
  auto &cache = impl_->playerHistory;
  const auto revision = GetRevision();
  if (cache && cache->stamp == impl_->validatedStamp && cache->revision == revision &&
      (!cache->library || chartLibraryVersion(cache->library.get()) == cache->libraryVersion))
    return cache->result;
  cache.reset();
  ChartDurationLookup durations(impl_->chartDatabasePath);
  bool complete = false;
  const auto result = loadPlayerHistory(impl_->sessionDatabase, durations, complete);
  if (complete && impl_->validatedStamp && durations.cacheable &&
      (!durations.library || durations.version))
    cache.emplace(*impl_->validatedStamp, revision, result, std::move(durations.library), durations.version);
  return result;
}

RecentScoreImprovements
ScoreRepository::LoadRecentScoreImprovements(std::int64_t nowUnixSeconds,
                                             int selectedLongNoteMode) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  RecentScoreImprovements result;
  if (!EnsureSessionDatabaseLocked()) return result;

  const auto now = static_cast<std::time_t>(nowUnixSeconds);
  std::tm localToday{};
#ifdef _WIN32
  if (localtime_s(&localToday, &now) != 0) return result;
#else
  if (localtime_r(&now, &localToday) == nullptr) return result;
#endif
  std::array<std::int64_t, 31> dayStarts{};
  for (std::size_t boundary = 0; boundary < dayStarts.size(); ++boundary) {
    auto localDay = localToday;
    localDay.tm_mday += static_cast<int>(boundary) -
                        static_cast<int>(result.score.size()) + 1;
    localDay.tm_hour = 0;
    localDay.tm_min = 0;
    localDay.tm_sec = 0;
    localDay.tm_isdst = -1;
    const auto start = std::mktime(&localDay);
    if (start == static_cast<std::time_t>(-1)) return result;
    dayStarts[boundary] = static_cast<std::int64_t>(start);
  }
  const int normalizedLongNoteMode =
      long_note_mode::normalizeSelectedValue(selectedLongNoteMode);
  const auto &cache = impl_->recentHistory;
  const auto revision = GetRevision();
  if (cache && impl_->validatedStamp == cache->stamp && cache->revision == revision &&
      cache->dayStarts == dayStarts && cache->longNoteMode == normalizedLongNoteMode)
    return cache->result;

  const auto hashExpr = normalizedSqlHash("s.chart_sha256");
  const auto clearRank = score_cache_queries::detail::fullComboClearRankExpr("s", {}, true);
  const auto applicable = "s.score_source=" +
      std::to_string(static_cast<int>(ScoreStorageSource::LocalGameplay)) +
      " AND s.ln_mode IN (-1,0,?1)";
  // Only recent hashes need earlier attempts. An assisted clear can advance
  // the lamp without qualifying as either an EX improvement or an EX baseline.
  const std::string query =
      "WITH touched AS MATERIALIZED (SELECT DISTINCT " + hashExpr + " AS hash FROM scores s "
      "WHERE s.created_at>=?2 AND s.created_at<?3 AND " + applicable +
      " AND " + hashExpr + "<>''), attempts AS (SELECT s.id,t.hash,s.created_at,"
      "CASE WHEN " + score_cache_queries::detail::scoreParticipatesInBestExpr("s") +
      " THEN s.score END AS score," + clearLampOrderSql(clearRank) +
      " AS clear_rank FROM touched t CROSS JOIN scores s WHERE " + hashExpr +
      "=t.hash AND s.created_at<?3 AND " + applicable +
      " AND " + score_cache_queries::detail::scoreParticipatesInBestExpr("s", true) +
      "), improvements AS (SELECT hash,created_at,score,clear_rank,"
      "COALESCE(MAX(score) OVER prior,0) AS old_score,"
      "COALESCE(MAX(clear_rank) OVER prior,0) AS old_clear FROM attempts "
      "WINDOW prior AS (PARTITION BY hash ORDER BY created_at,id ROWS BETWEEN "
      "UNBOUNDED PRECEDING AND 1 PRECEDING)) "
      "SELECT hash,CAST(strftime('%s',created_at) AS INTEGER),score>old_score,clear_rank>old_clear "
      "FROM improvements WHERE created_at>=?2 AND (score>old_score OR clear_rank>old_clear)";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->sessionDatabase, query, statement,
          "loading recent score improvements", logSqlErrorText)) {
    return result;
  }
  if (sqlite3_bind_int(statement, 1, normalizedLongNoteMode) != SQLITE_OK ||
      !bindSqliteText(statement, 2, recap::utcTime(dayStarts.front())) ||
      !bindSqliteText(statement, 3, recap::utcTime(dayStarts.back()))) {
    logSqlErrorText("binding recent score improvement range",
                    sqlite3_errmsg(impl_->sessionDatabase));
    return result;
  }
  int rc;
  while ((rc = sqlite3_step(statement.get())) == SQLITE_ROW) {
    const std::string hash = sqliteColumnString(statement.get(), 0);
    const auto playedAt = sqlite3_column_int64(statement.get(), 1);
    const auto boundary = std::ranges::upper_bound(dayStarts, playedAt);
    if (boundary == dayStarts.begin() || boundary == dayStarts.end()) continue;
    const auto day = result.score.size() -
                     static_cast<std::size_t>(boundary - dayStarts.begin());
    if (sqlite3_column_int(statement.get(), 2) != 0) {
      result.score[day].insert(hash);
    }
    if (sqlite3_column_int(statement.get(), 3) != 0) {
      result.lamp[day].insert(hash);
    }
  }
  if (rc != SQLITE_DONE) {
    logSqlErrorText("reading recent score improvements", sqlite3_errmsg(impl_->sessionDatabase));
    return {};
  }
  if (impl_->validatedStamp)
    impl_->recentHistory.emplace(*impl_->validatedStamp, revision, dayStarts, normalizedLongNoteMode, result);
  return result;
}

std::optional<ScoreBestSnapshot> ScoreRepository::LoadBestClearScore(
    const bms_parser::ChartMeta &chartMeta,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &excludeAttemptId,
    int selectedLongNoteMode,
    const std::optional<std::string> &beforeAttemptId) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return std::nullopt;
  }
  return score_repository_detail::LoadBestClearScoreOnConnection(
      impl_->sessionDatabase, chartMeta, beforeCreatedAt, excludeAttemptId,
      selectedLongNoteMode, beforeAttemptId);
}

std::optional<ScoreBestSnapshot> ScoreRepository::LoadBestScoreForRuleset(
    const bms_parser::ChartMeta &chartMeta,
    const RulesetDescriptor &requiredRuleset, int selectedLongNoteMode) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return std::nullopt;
  }
  return score_repository_detail::LoadBestScoreOnConnection(
      impl_->sessionDatabase, chartMeta, std::nullopt, std::nullopt,
      selectedLongNoteMode, &requiredRuleset);
}

std::optional<ScoreBestSnapshot>
score_repository_detail::LoadBestScoreOnConnection(
    sqlite3 *db, const bms_parser::ChartMeta &chartMeta,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &excludeAttemptId,
    int selectedLongNoteMode, const RulesetDescriptor *requiredRuleset,
    const std::optional<std::string> &beforeAttemptId, bool includeImported) {
  const auto match = scoreChartMatchFor(chartMeta);
  const std::string cutoff = beforeCreatedAt.value_or("");
  const int longNoteMode =
      scoreLongNoteModeForClearLamp(chartMeta, selectedLongNoteMode);
  const bool legacyLongNoteModeFallback = longNoteMode == 1;
  const std::string effectiveClearRank =
      score_cache_queries::detail::fullComboClearRankExpr("s", {}, true);
  const auto bestOrder = score_cache_queries::detail::bestScoreOrderKey(
      "s", effectiveClearRank, "id");

  std::string query = "SELECT score, max_score, max_combo, combo_break, "
      "COALESCE(bad_points, CAST(bad AS INTEGER) + CAST(poor AS INTEGER) + "
      "CAST(kpoor AS INTEGER)), fast, slow, final_gauge, ";
  query += effectiveClearRank +
           ", created_at, provenance_json, score_source, attempt_id "
           "FROM scores s WHERE ";
  query += scoreChartMatchPredicate();
  query += " AND " +
           score_cache_queries::detail::scoreParticipatesInBestExpr("s") +
           " AND (ln_mode = ? OR ln_mode = -1 OR (? != 0 AND ln_mode = 0)) ";
  if (!includeImported || requiredRuleset != nullptr)
    query += "AND s.score_source = " +
        std::to_string(static_cast<int>(ScoreStorageSource::LocalGameplay)) + " ";
  query += beforeAttemptId
      ? "AND (s.created_at, s.id) < ("
        "COALESCE((SELECT created_at FROM scores WHERE attempt_id = ?), ?), "
        "COALESCE((SELECT id FROM scores WHERE attempt_id = ?), 0)) "
      : "AND (? = '' OR created_at < ?) ";
  if (excludeAttemptId.has_value()) {
    query += "AND (attempt_id IS NULL OR attempt_id <> ?) ";
  }
  if (requiredRuleset != nullptr) {
    query += "AND ruleset_version IN (?, ?) ";
  }
  query +=
      "ORDER BY CASE WHEN ln_mode = ? OR ln_mode = -1 THEN 0 ELSE 1 END, " +
           score_cache_queries::detail::bestScoreOrderBySql(bestOrder);

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "loading best score",
                                    logSqlErrorText)) {
    return std::nullopt;
  }

  int bindIndex = 1;
  bindIndex = bindScoreChartMatch(stmt.get(), bindIndex, match);
  sqlite3_bind_int(stmt.get(), bindIndex++, longNoteMode);
  sqlite3_bind_int(stmt.get(), bindIndex++, legacyLongNoteModeFallback ? 1 : 0);
  if (beforeAttemptId) {
    bindSqliteText(stmt.get(), bindIndex++, *beforeAttemptId);
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
    bindSqliteText(stmt.get(), bindIndex++, *beforeAttemptId);
  } else {
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
  }
  if (excludeAttemptId.has_value()) {
    bindSqliteText(stmt.get(), bindIndex++, *excludeAttemptId);
  }
  if (requiredRuleset != nullptr) {
    sqlite3_bind_int(stmt.get(), bindIndex++, requiredRuleset->version);
    const auto previous = previousBestScoreCompatibleRuleset(*requiredRuleset);
    sqlite3_bind_int(stmt.get(), bindIndex++, previous ? previous->version
                                                    : requiredRuleset->version);
  }
  sqlite3_bind_int(stmt.get(), bindIndex++, longNoteMode);

  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    if (requiredRuleset != nullptr) {
      std::string provenanceError;
      const auto provenance = deserializeScoreProvenance(
          sqliteColumnString(stmt.get(), 10), provenanceError);
      const auto previous = previousBestScoreCompatibleRuleset(*requiredRuleset);
      if (!provenance || (provenance->ruleset != *requiredRuleset &&
                          (!previous || provenance->ruleset != *previous))) {
        continue;
      }
    }

    ScoreBestSnapshot snapshot;
    snapshot.score = sqlite3_column_int(stmt.get(), 0);
    snapshot.maxScore = sqlite3_column_int(stmt.get(), 1);
    snapshot.fast = sqlite3_column_int(stmt.get(), 5);
    snapshot.slow = sqlite3_column_int(stmt.get(), 6);
    const bool imported = sqlite3_column_int(stmt.get(), 11) ==
                          static_cast<int>(ScoreStorageSource::ImportedIr);
    if (!imported) {
      snapshot.maxCombo = sqlite3_column_int(stmt.get(), 2);
      snapshot.comboBreak = sqlite3_column_int(stmt.get(), 3);
      if (sqlite3_column_type(stmt.get(), 4) == SQLITE_INTEGER) {
        const sqlite3_int64 badPoints = sqlite3_column_int64(stmt.get(), 4);
        if (badPoints >= 0 && badPoints <= std::numeric_limits<int>::max()) {
          snapshot.badPoints = static_cast<int>(badPoints);
        }
      }
      snapshot.finalGauge =
          static_cast<float>(sqlite3_column_double(stmt.get(), 7));
    }
    snapshot.clearType = normalizeClearLamp(sqlite3_column_int(stmt.get(), 8));
    snapshot.createdAt = sqliteColumnString(stmt.get(), 9);
    if (sqlite3_column_type(stmt.get(), 12) == SQLITE_TEXT) {
      snapshot.attemptId = sqliteColumnString(stmt.get(), 12);
    }
    snapshot.source =
        imported ? ScoreBestSource::ImportedIr : ScoreBestSource::Local;
    return snapshot;
  }
  return std::nullopt;
}

std::optional<ChartScoreHistorySnapshot>
score_repository_detail::LoadChartScoreHistoryOnConnection(
    sqlite3 *db, const bms_parser::ChartMeta &chartMeta,
    int selectedLongNoteMode) {
  // PlayDataAccessor.readScoreData() reads the one local ScoreData row for
  // the chart SHA-256 and its effective LN mode.  The attempt store keeps
  // those plays separately, so reconstruct the fields ScoreData.update()
  // retains: judgement counts from the first high-EX-score attempt and the
  // date from the latest play. Imported IR rows have no source counterpart.
  const std::string hash = normalizedHash(chartMeta.SHA256);
  const int longNoteMode =
      scoreLongNoteModeForClearLamp(chartMeta, selectedLongNoteMode);
  const std::string predicate = normalizedSqlHash("s.chart_sha256") +
                                " = ? AND s.ln_mode = ? AND s.score_source = " +
                                std::to_string(static_cast<int>(
                                    ScoreStorageSource::LocalGameplay));

  SqliteStatementHandle bestStatement;
  const std::string bestQuery =
      "SELECT CAST(s.pgreat AS INTEGER) * 2 + CAST(s.great AS INTEGER), "
      "s.max_score, s.pgreat, s.great, s.good, s.bad, "
      "s.poor FROM scores s WHERE " +
      predicate + " ORDER BY CAST(s.pgreat AS INTEGER) * 2 + "
                  "CAST(s.great AS INTEGER) DESC, s.id ASC LIMIT 1";
  if (!prepareSqliteStatementLogged(db, bestQuery, bestStatement,
                                    "loading score history",
                                    logSqlErrorText)) {
    return std::nullopt;
  }
  bindSqliteText(bestStatement.get(), 1, hash);
  sqlite3_bind_int(bestStatement.get(), 2, longNoteMode);
  if (sqlite3_step(bestStatement.get()) != SQLITE_ROW) {
    return std::nullopt;
  }

  ChartScoreHistorySnapshot snapshot;
  snapshot.score = sqlite3_column_int(bestStatement.get(), 0);
  snapshot.maxScore = sqlite3_column_int(bestStatement.get(), 1);
  snapshot.totalNotes = snapshot.maxScore / 2;
  for (int index = 0; index < 5; ++index) {
    snapshot.judgementCounts[static_cast<std::size_t>(index)] =
        sqlite3_column_int(bestStatement.get(), index + 2);
  }

  SqliteStatementHandle lastPlayedStatement;
  const std::string lastPlayedQuery =
      "SELECT CAST(strftime('%s', MAX(s.created_at)) AS INTEGER) "
      "FROM scores s WHERE " +
      predicate;
  if (!prepareSqliteStatementLogged(db, lastPlayedQuery, lastPlayedStatement,
                                    "loading score history timestamp",
                                    logSqlErrorText)) {
    return std::nullopt;
  }
  bindSqliteText(lastPlayedStatement.get(), 1, hash);
  sqlite3_bind_int(lastPlayedStatement.get(), 2, longNoteMode);
  if (sqlite3_step(lastPlayedStatement.get()) == SQLITE_ROW &&
      sqlite3_column_type(lastPlayedStatement.get(), 0) == SQLITE_INTEGER) {
    snapshot.lastPlayedUnixSeconds =
        static_cast<std::int64_t>(sqlite3_column_int64(lastPlayedStatement.get(), 0));
  }
  return snapshot;
}

namespace {
PlayerScoreHistorySnapshot loadPlayerHistory(sqlite3 *db, ChartDurationLookup &chartDurations,
                                            bool &complete) {
  // PlayDataAccessor.updatePlayerData() records every local play in
  // PlayerData, summing its five judgement families and counting clears above
  // ClearType.Failed. Aso's attempt table is the corresponding local source;
  // imported IR data is not a player play and must not participate.  A course
  // attempt has its own aggregate row rather than a chart score row, but it
  // is still one local PlayerData play.
  const std::string query =
      "SELECT COUNT(*), "
      "SUM(CASE WHEN clear_type > ? THEN 1 ELSE 0 END), "
      "SUM(pgreat), SUM(great), SUM(good), SUM(bad), SUM(poor), "
      "SUM(play_duration_seconds) "
      "FROM ("
      "SELECT clear_type, pgreat, great, good, bad, poor, "
      "play_duration_seconds FROM scores WHERE score_source = ? "
      "UNION ALL "
      "SELECT clear_type, pgreat, great, good, bad, poor, 0 "
      "FROM course_scores)";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(db, query, statement,
                                    "loading player score history",
                                    logSqlErrorText)) {
    return {};
  }
  sqlite3_bind_int(statement.get(), 1, kClearTypeFailedRank);
  sqlite3_bind_int(statement.get(), 2,
                   static_cast<int>(ScoreStorageSource::LocalGameplay));
  if (sqlite3_step(statement.get()) != SQLITE_ROW) {
    return {};
  }

  PlayerScoreHistorySnapshot snapshot;
  snapshot.playCount = sqlite3_column_int(statement.get(), 0);
  snapshot.clearCount = sqlite3_column_int(statement.get(), 1);
  for (int index = 0; index < 5; ++index) {
    snapshot.judgementCounts[static_cast<std::size_t>(index)] =
        sqlite3_column_int(statement.get(), index + 2);
  }
  snapshot.playDurationSeconds = sqlite3_column_int64(statement.get(), 7);

  SqliteStatementHandle courseStatement;
  if (!prepareSqliteStatementLogged(db, "SELECT provenance_json FROM "
                                       "course_scores",
                                    courseStatement,
                                    "loading course player history duration",
                                    logSqlErrorText)) {
    return snapshot;
  }
  bool durationSaturated = false;
  int rc = SQLITE_OK;
  while (!durationSaturated && (rc = sqlite3_step(courseStatement.get())) == SQLITE_ROW) {
    std::string provenanceError;
    const auto provenance = deserializeScoreProvenance(
        sqliteColumnString(courseStatement.get(), 0), provenanceError);
    if (!provenance.has_value()) continue;
    for (const auto &stage : provenance->stages) {
      const std::int64_t duration =
          stage.playDurationSeconds > 0
              ? stage.playDurationSeconds
              : chartDurations.duration(stage).value_or(0);
      if (duration <= 0) continue;
      if (snapshot.playDurationSeconds >
          std::numeric_limits<std::int64_t>::max() -
              duration) {
        snapshot.playDurationSeconds = std::numeric_limits<std::int64_t>::max();
        durationSaturated = true;
        break;
      }
      snapshot.playDurationSeconds += duration;
    }
  }
  complete = durationSaturated || rc == SQLITE_DONE;
  return snapshot;
}
} // namespace

std::optional<ScoreBestSnapshot>
score_repository_detail::LoadBestClearScoreOnConnection(
    sqlite3 *db, const bms_parser::ChartMeta &chartMeta,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &excludeAttemptId,
    int selectedLongNoteMode,
    const std::optional<std::string> &beforeAttemptId, bool includeImported) {
  const auto match = scoreChartMatchFor(chartMeta);
  const std::string cutoff = beforeCreatedAt.value_or("");
  const int longNoteMode =
      scoreLongNoteModeForClearLamp(chartMeta, selectedLongNoteMode);
  const bool legacyLongNoteModeFallback = longNoteMode == 1;
  const std::string effectiveClearRank =
      score_cache_queries::detail::fullComboClearRankExpr("s", {}, true);

  std::string query = "SELECT score, max_score, max_combo, combo_break, "
      "COALESCE(bad_points, CAST(bad AS INTEGER) + CAST(poor AS INTEGER) + "
      "CAST(kpoor AS INTEGER)), fast, slow, final_gauge, ";
  query += effectiveClearRank +
           ", created_at, score_source, attempt_id "
           "FROM scores s WHERE ";
  query += scoreChartMatchPredicate();
  query += " AND " + score_cache_queries::detail::scoreParticipatesInBestExpr("s", true);
  // Replay/result consumers require a local attempt; personal goals also admit
  // the imported lamp evidence already shown by the selector's clear cache.
  if (!includeImported)
    query += " AND s.score_source = " +
        std::to_string(static_cast<int>(ScoreStorageSource::LocalGameplay));
  query += " AND (ln_mode = ? OR ln_mode = -1 OR (? != 0 AND ln_mode = 0)) ";
  query += beforeAttemptId
      ? "AND (s.created_at, s.id) < ("
        "COALESCE((SELECT created_at FROM scores WHERE attempt_id = ?), ?), "
        "COALESCE((SELECT id FROM scores WHERE attempt_id = ?), 0)) "
      : "AND (? = '' OR created_at < ?) ";
  if (excludeAttemptId.has_value()) {
    query += "AND (attempt_id IS NULL OR attempt_id <> ?) ";
  }
  query += "ORDER BY CASE WHEN ln_mode = ? OR ln_mode = -1 THEN 0 ELSE 1 END, " +
           clearLampOrderSql(effectiveClearRank) + " DESC, s.score DESC, s.created_at DESC, "
           "s.id DESC";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "loading best clear",
                                    logSqlErrorText)) {
    return std::nullopt;
  }

  int bindIndex = 1;
  bindIndex = bindScoreChartMatch(stmt.get(), bindIndex, match);
  sqlite3_bind_int(stmt.get(), bindIndex++, longNoteMode);
  sqlite3_bind_int(stmt.get(), bindIndex++, legacyLongNoteModeFallback ? 1 : 0);
  if (beforeAttemptId) {
    bindSqliteText(stmt.get(), bindIndex++, *beforeAttemptId);
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
    bindSqliteText(stmt.get(), bindIndex++, *beforeAttemptId);
  } else {
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
  }
  if (excludeAttemptId.has_value()) {
    bindSqliteText(stmt.get(), bindIndex++, *excludeAttemptId);
  }
  sqlite3_bind_int(stmt.get(), bindIndex++, longNoteMode);

  if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
    return std::nullopt;
  }

  ScoreBestSnapshot snapshot;
  snapshot.score = sqlite3_column_int(stmt.get(), 0);
  snapshot.maxScore = sqlite3_column_int(stmt.get(), 1);
  snapshot.fast = sqlite3_column_int(stmt.get(), 5);
  snapshot.slow = sqlite3_column_int(stmt.get(), 6);
  const bool imported = sqlite3_column_int(stmt.get(), 10) ==
                        static_cast<int>(ScoreStorageSource::ImportedIr);
  if (!imported) {
    snapshot.maxCombo = sqlite3_column_int(stmt.get(), 2);
    snapshot.comboBreak = sqlite3_column_int(stmt.get(), 3);
    if (sqlite3_column_type(stmt.get(), 4) == SQLITE_INTEGER) {
      const sqlite3_int64 badPoints = sqlite3_column_int64(stmt.get(), 4);
      if (badPoints >= 0 && badPoints <= std::numeric_limits<int>::max()) {
        snapshot.badPoints = static_cast<int>(badPoints);
      }
    }
    snapshot.finalGauge =
        static_cast<float>(sqlite3_column_double(stmt.get(), 7));
  }
  snapshot.clearType = normalizeClearLamp(sqlite3_column_int(stmt.get(), 8));
  snapshot.createdAt = sqliteColumnString(stmt.get(), 9);
  if (sqlite3_column_type(stmt.get(), 11) == SQLITE_TEXT) {
    snapshot.attemptId = sqliteColumnString(stmt.get(), 11);
  }
  snapshot.source =
      imported ? ScoreBestSource::ImportedIr : ScoreBestSource::Local;
  return snapshot;
}

std::optional<ScoreBestSnapshot>
ScoreRepository::LoadBestCourseScore(const CoursePlaySession &session,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &beforeAttemptId) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return std::nullopt;
  }
  return score_repository_detail::LoadBestCourseScoreOnConnection(
      impl_->sessionDatabase, session, beforeCreatedAt, beforeAttemptId);
}

std::optional<ScoreBestSnapshot>
ScoreRepository::LoadBestCourseClearScore(const CoursePlaySession &session,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &beforeAttemptId) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return std::nullopt;
  }
  return score_repository_detail::LoadBestCourseScoreOnConnection(
      impl_->sessionDatabase, session, beforeCreatedAt, beforeAttemptId, true);
}

CourseSelectorOptionScores ScoreRepository::LoadCourseSelectorOptionScores(
    std::string_view courseKey, int legacyCourseId, int longNoteMode,
    bool doublePlay) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  CourseSelectorOptionScores scores;
  if (!EnsureSessionDatabaseLocked()) return scores;

  const std::string query =
      "SELECT score,max_score,COALESCE(bad_points,bad + poor + kpoor)," +
      score_cache_queries::detail::courseClearRankExpr("c") + ",play_option,"
      "provenance_json FROM course_scores c WHERE "
      "((?1<>'' AND course_key=?1) OR "
      "(COALESCE(course_key,'')='' AND course_id=?2)) AND "
      "(ln_mode=?3 OR ln_mode=-1) AND " +
      score_cache_queries::detail::scoreParticipatesInBestExpr("c");
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->sessionDatabase, query, statement,
          "loading selector course option scores", logSqlErrorText)) {
    return scores;
  }
  bindSqliteTextView(statement.get(), 1, courseKey);
  sqlite3_bind_int(statement.get(), 2, legacyCourseId);
  sqlite3_bind_int(statement.get(), 3,
                   long_note_mode::normalizeValue(longNoteMode));

  const auto optionIndex = [](std::string_view option) {
    return replay::projectedBeatorajaReplayOptionIndex(option).value_or(0);
  };
  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(statement.get())) == SQLITE_ROW) {
    std::string player1 = sqliteColumnString(statement.get(), 4);
    std::string player2 = "NORMAL";
    bool flip = false;
    std::string provenanceError;
    const auto provenance = deserializeScoreProvenance(
        sqliteColumnString(statement.get(), 5), provenanceError);
    if (provenance && provenance->ruleset.version > 0) {
      player1 = provenance->player1.option;
      player2 = provenance->player2.option;
      flip = provenance->doublePlayFlip;
    }

    const int first = optionIndex(player1);
    const int second = optionIndex(player2);
    int bucket = 0;
    if (first > 0 || (doublePlay && (second > 0 || flip))) bucket = 2;
    if (first == 1 && (!doublePlay || (second == 1 && flip))) bucket = 1;

    ScoreBestSnapshot row{
        .score = sqlite3_column_int(statement.get(), 0),
        .maxScore = sqlite3_column_int(statement.get(), 1),
        .clearType = normalizeClearLamp(sqlite3_column_int(statement.get(), 3)),
    };
    if (sqlite3_column_type(statement.get(), 2) == SQLITE_INTEGER) {
      row.badPoints = sqlite3_column_int(statement.get(), 2);
    }
    auto &aggregate = scores[static_cast<std::size_t>(bucket)];
    if (!aggregate) {
      aggregate = row;
      continue;
    }
    aggregate->score = std::max(aggregate->score, row.score);
    aggregate->maxScore = std::max(aggregate->maxScore, row.maxScore);
    aggregate->clearType = bestClearLamp(aggregate->clearType, row.clearType);
    if (row.badPoints &&
        (!aggregate->badPoints || *row.badPoints < *aggregate->badPoints)) {
      aggregate->badPoints = row.badPoints;
    }
  }
  if (rc != SQLITE_DONE) {
    logSqlError("loading selector course option scores",
                impl_->sessionDatabase);
    return {};
  }
  return scores;
}

std::optional<ScoreBestSnapshot>
score_repository_detail::LoadBestCourseScoreOnConnection(
    sqlite3 *db, const CoursePlaySession &session,
    const std::optional<std::string> &beforeCreatedAt,
    const std::optional<std::string> &beforeAttemptId, bool preferClear) {
  const std::string courseKey = courseKeyForSession(session);
  const int lnMode = long_note_mode::normalizeValue(session.longNoteMode);
  std::string query =
      "SELECT score, max_score, max_combo, combo_break, fast, slow, "
      "final_gauge, " + score_cache_queries::detail::courseClearRankExpr("c") +
      " AS effective_clear_type, created_at, attempt_id FROM course_scores c "
      "WHERE ((? != '' AND course_key = ?) OR "
      "(COALESCE(course_key, '') = '' AND course_id = ?)) "
      "AND " +
      score_cache_queries::detail::scoreParticipatesInBestExpr("c") +
      " "
      "AND (ln_mode = ? OR ln_mode = -1) ";
  query += beforeAttemptId
      ? "AND (c.created_at, c.id) < ("
        "COALESCE((SELECT created_at FROM course_scores WHERE attempt_id = ?), ?), "
        "COALESCE((SELECT id FROM course_scores WHERE attempt_id = ?), 0)) "
      : "AND (? = '' OR created_at < ?) ";
  query += preferClear
      ? "ORDER BY " + clearLampOrderSql("effective_clear_type") +
            " DESC, score DESC, created_at DESC, id DESC LIMIT 1"
      : "ORDER BY score DESC, " + clearLampOrderSql("effective_clear_type") +
            " DESC, created_at DESC, id DESC LIMIT 1";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, query, stmt, "loading best course score", logSqlErrorText)) {
    return std::nullopt;
  }

  int bindIndex = 1;
  bindSqliteText(stmt.get(), bindIndex++, courseKey);
  bindSqliteText(stmt.get(), bindIndex++, courseKey);
  sqlite3_bind_int(stmt.get(), bindIndex++, session.courseId);
  sqlite3_bind_int(stmt.get(), bindIndex++, lnMode);
  const std::string cutoff = beforeCreatedAt.value_or("");
  if (beforeAttemptId) {
    bindSqliteText(stmt.get(), bindIndex++, *beforeAttemptId);
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
    bindSqliteText(stmt.get(), bindIndex++, *beforeAttemptId);
  } else {
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
    bindSqliteText(stmt.get(), bindIndex++, cutoff);
  }

  if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
    return std::nullopt;
  }

  ScoreBestSnapshot snapshot;
  snapshot.score = sqlite3_column_int(stmt.get(), 0);
  snapshot.maxScore = sqlite3_column_int(stmt.get(), 1);
  snapshot.maxCombo = sqlite3_column_int(stmt.get(), 2);
  snapshot.comboBreak = sqlite3_column_int(stmt.get(), 3);
  snapshot.fast = sqlite3_column_int(stmt.get(), 4);
  snapshot.slow = sqlite3_column_int(stmt.get(), 5);
  snapshot.finalGauge =
      static_cast<float>(sqlite3_column_double(stmt.get(), 6));
  snapshot.clearType = normalizeClearLamp(sqlite3_column_int(stmt.get(), 7));
  snapshot.createdAt = sqliteColumnString(stmt.get(), 8);
  if (sqlite3_column_type(stmt.get(), 9) == SQLITE_TEXT) {
    snapshot.attemptId = sqliteColumnString(stmt.get(), 9);
  }
  return snapshot;
}

CourseScoreRecoveryResult ScoreRepository::RecoverCourseRecords(
    std::span<const course_identity::Definition> definitions) {
  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.errorMessage = "score database validation failed"};
  }
  return score_repository_detail::RecoverCourseRecordsOnConnection(
      impl_->sessionDatabase, definitions);
}

CourseScoreRecoveryResult
score_repository_detail::RecoverCourseRecordsOnConnection(
    sqlite3 *db, std::span<const course_identity::Definition> definitions) {
  CourseScoreRecoveryResult result;
  if (db == nullptr) {
    result.errorMessage = "score database is unavailable";
    return result;
  }

  const auto definitionBucketKey = [](std::string_view canonicalConstraints,
                                      std::size_t chartCount, bool sha256,
                                      std::string_view firstHash) {
    std::string key = std::to_string(canonicalConstraints.size());
    key.push_back(':');
    key.append(canonicalConstraints);
    key.push_back(':');
    key += std::to_string(chartCount);
    key += sha256 ? ":sha256:" : ":md5:";
    key.append(firstHash);
    return key;
  };
  std::unordered_map<std::string,
                     std::vector<const course_identity::Definition *>>
      definitionBuckets;
  std::unordered_set<std::string> currentKeys;
  for (const auto &definition : definitions) {
    const std::string canonicalConstraints =
        course_identity::canonicalConstraintPayload(definition.constraintJson);
    if (!course_identity::isCanonicalKey(definition.courseKey) ||
        definition.charts.empty() || canonicalConstraints.empty() ||
        course_identity::makeCourseKey(definition.charts,
                                       definition.constraintJson)
            .empty()) {
      continue;
    }
    currentKeys.insert(definition.courseKey);
    const auto &firstChart = definition.charts.front();
    const std::string firstSha256 = normalizedHash(firstChart.sha256);
    const std::string firstMd5 = normalizedHash(firstChart.md5);
    if (!firstSha256.empty()) {
      definitionBuckets[definitionBucketKey(canonicalConstraints,
                                            definition.charts.size(), true,
                                            firstSha256)]
          .push_back(&definition);
    }
    if (!firstMd5.empty()) {
      definitionBuckets[definitionBucketKey(canonicalConstraints,
                                            definition.charts.size(), false,
                                            firstMd5)]
          .push_back(&definition);
    }
  }

  const bool callerOwnsTransaction = sqlite3_get_autocommit(db) == 0;
  const char *beginQuery = callerOwnsTransaction
                               ? "SAVEPOINT asobmashow_score_course_recovery"
                               : "BEGIN IMMEDIATE TRANSACTION";
  const char *commitQuery = callerOwnsTransaction
                                ? "RELEASE asobmashow_score_course_recovery"
                                : "COMMIT";
  const char *rollbackQuery =
      callerOwnsTransaction
          ? "ROLLBACK TO asobmashow_score_course_recovery; RELEASE "
            "asobmashow_score_course_recovery"
          : "ROLLBACK";
  std::string transactionError;
  SqliteTransactionHandle transaction(db, beginQuery, transactionError,
                                      commitQuery, rollbackQuery);
  if (!transaction.active()) {
    result.errorMessage =
        "could not start score recovery transaction: " + transactionError;
    return result;
  }

  struct StoredCourseScore {
    sqlite3_int64 id = 0;
    int legacyCourseId = 0;
    int totalCharts = 0;
    std::string courseKey;
    std::string legacyCourseKey;
    std::string courseName;
    std::string courseGroupName;
    std::string constraintJson;
  };
  std::vector<StoredCourseScore> rows;
  SqliteStatementHandle selectStmt;
  if (!prepareSqliteStatementLogged(
          db,
          "SELECT id, COALESCE(course_id, 0), COALESCE(course_key, ''), "
          "legacy_course_key, COALESCE(course_name, ''), "
          "COALESCE(course_group_name, ''), COALESCE(constraint_json, ''), "
          "total_charts FROM course_scores ORDER BY id",
          selectStmt, "reading course scores for identity recovery",
          logSqlErrorText)) {
    result.errorMessage = sqliteDatabaseError(db);
    return result;
  }
  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(selectStmt.get())) == SQLITE_ROW) {
    rows.push_back({
        .id = sqlite3_column_int64(selectStmt.get(), 0),
        .legacyCourseId = sqlite3_column_int(selectStmt.get(), 1),
        .totalCharts = sqlite3_column_int(selectStmt.get(), 7),
        .courseKey = sqliteColumnString(selectStmt.get(), 2),
        .legacyCourseKey = sqliteColumnString(selectStmt.get(), 3),
        .courseName = sqliteColumnString(selectStmt.get(), 4),
        .courseGroupName = sqliteColumnString(selectStmt.get(), 5),
        .constraintJson = sqliteColumnString(selectStmt.get(), 6),
    });
  }
  if (rc != SQLITE_DONE) {
    result.errorMessage = sqliteDatabaseError(db);
    return result;
  }
  selectStmt.reset();

  struct CourseKeyRewrite {
    sqlite3_int64 id = 0;
    std::string courseKey;
  };
  std::vector<CourseKeyRewrite> rewrites;
  std::unordered_map<std::string, std::optional<std::string>>
      rawEvidenceResolutions;
  const auto resolveRawEvidence = [&](const std::string &rawEvidence) {
    const auto cached = rawEvidenceResolutions.find(rawEvidence);
    if (cached != rawEvidenceResolutions.end()) {
      return cached->second;
    }

    std::optional<std::string> resolvedKey;
    const auto parsed = course_identity::parseLegacyScoreKey(rawEvidence);
    if (parsed.has_value() && !parsed->charts.empty()) {
      const std::string canonicalConstraints =
          course_identity::canonicalConstraintPayload(parsed->constraintJson);
      const auto &firstChart = parsed->charts.front();
      const std::string firstSha256 = normalizedHash(firstChart.sha256);
      const std::string firstMd5 = normalizedHash(firstChart.md5);
      std::unordered_set<const course_identity::Definition *> candidates;
      const auto collectCandidates = [&](bool sha256,
                                         const std::string &firstHash) {
        if (firstHash.empty()) {
          return;
        }
        const auto bucket = definitionBuckets.find(definitionBucketKey(
            canonicalConstraints, parsed->charts.size(), sha256, firstHash));
        if (bucket == definitionBuckets.end()) {
          return;
        }
        candidates.insert(bucket->second.begin(), bucket->second.end());
      };
      collectCandidates(true, firstSha256);
      collectCandidates(false, firstMd5);

      course_identity::Definition legacyDefinition{
          .constraintJson = parsed->constraintJson,
          .charts = parsed->charts,
      };
      std::unordered_set<std::string> matchingKeys;
      for (const auto *definition : candidates) {
        if (course_identity::sameDefinition(legacyDefinition, *definition)) {
          matchingKeys.insert(definition->courseKey);
        }
      }
      if (matchingKeys.size() == 1) {
        resolvedKey = *matchingKeys.begin();
      }
    }
    rawEvidenceResolutions.emplace(rawEvidence, resolvedKey);
    return resolvedKey;
  };
  for (const auto &row : rows) {
    std::string resultingKey = row.courseKey;
    std::string rawEvidence = row.legacyCourseKey;
    if (rawEvidence.empty() && !row.courseKey.empty() &&
        !course_identity::isCanonicalKey(row.courseKey)) {
      rawEvidence = row.courseKey;
    }

    if (!rawEvidence.empty()) {
      const auto resolvedKey = resolveRawEvidence(rawEvidence);
      if (resolvedKey.has_value() && !resolvedKey->empty()) {
        resultingKey = *resolvedKey;
        if (resultingKey != row.courseKey) {
          rewrites.push_back({.id = row.id, .courseKey = resultingKey});
        }
      }
    }

    if (!currentKeys.contains(resultingKey) || row.totalCharts <= 0) {
      continue;
    }
    const std::string canonicalConstraint =
        course_identity::canonicalConstraintPayload(row.constraintJson);
    if (canonicalConstraint.empty()) {
      continue;
    }
    result.evidence.push_back({
        .legacyCourseId = row.legacyCourseId,
        .totalCharts = row.totalCharts,
        .courseName = row.courseName,
        .courseGroupName = row.courseGroupName,
        .canonicalConstraintPayload = canonicalConstraint,
        .courseKey = resultingKey,
    });
  }

  SqliteStatementHandle updateStmt;
  if (!rewrites.empty() &&
      !prepareSqliteStatementLogged(
          db, "UPDATE course_scores SET course_key = ?1 WHERE id = ?2",
          updateStmt, "preparing course score recovery update",
          logSqlErrorText)) {
    result.errorMessage = sqliteDatabaseError(db);
    result.evidence.clear();
    return result;
  }
  int changedRows = 0;
  for (const auto &rewrite : rewrites) {
    bindSqliteText(updateStmt.get(), 1, rewrite.courseKey);
    sqlite3_bind_int64(updateStmt.get(), 2, rewrite.id);
    if (sqlite3_step(updateStmt.get()) != SQLITE_DONE) {
      result.errorMessage = sqliteDatabaseError(db);
      result.evidence.clear();
      return result;
    }
    changedRows += sqlite3_changes(db);
    sqlite3_reset(updateStmt.get());
    sqlite3_clear_bindings(updateStmt.get());
  }

  std::ranges::sort(result.evidence, [](const CourseScoreEvidence &left,
                                        const CourseScoreEvidence &right) {
    return std::tie(left.legacyCourseId, left.courseName, left.courseGroupName,
                    left.canonicalConstraintPayload, left.totalCharts,
                    left.courseKey) <
           std::tie(right.legacyCourseId, right.courseName,
                    right.courseGroupName, right.canonicalConstraintPayload,
                    right.totalCharts, right.courseKey);
  });
  result.evidence.erase(
      std::unique(result.evidence.begin(), result.evidence.end()),
      result.evidence.end());

  if (!transaction.commit(transactionError)) {
    result.errorMessage =
        "could not commit score recovery transaction: " + transactionError;
    result.evidence.clear();
    return result;
  }
  if (changedRows > 0) {
    gScoreRevision.fetch_add(1, std::memory_order_relaxed);
  }
  return result;
}

ScoreClearRankCache ScoreRepository::LoadBestClearRanks() {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  ScoreClearRankCache cache;
  if (!EnsureSessionDatabaseLocked()) {
    return cache;
  }
  return score_repository_detail::LoadBestClearRanksOnConnection(
      impl_->sessionDatabase);
}

ScoreClearRankCache ScoreRepository::LoadLocalBestClearRanks() {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  ScoreClearRankCache cache;
  if (!EnsureSessionDatabaseLocked()) {
    return cache;
  }
  return score_repository_detail::LoadLocalBestClearRanksOnConnection(
      impl_->sessionDatabase);
}

ScoreClearRankCache
score_repository_detail::LoadLocalBestClearRanksOnConnection(
    sqlite3 *database, std::string_view schema) {
  profile_database_activity::ReadGuard operation;
  ScoreClearRankCache cache;
  if (database != nullptr) {
    loadLocalBestChartRanks(database, cache, schema);
    loadBestCourseRanks(database, cache, schema);
  }
  return cache;
}

ScoreClearRankCache score_repository_detail::LoadBestClearRanksOnConnection(
    sqlite3 *db, std::string_view schema) {
  profile_database_activity::ReadGuard operation;
  ScoreClearRankCache cache;
  if (db != nullptr) {
    loadBestChartRanks(db, cache, schema);
    loadBestCourseRanks(db, cache, schema);
  }
  return cache;
}

ScoreBestCache ScoreRepository::LoadBestScores() {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  ScoreBestCache cache;
  if (!EnsureSessionDatabaseLocked()) {
    return cache;
  }
  return score_repository_detail::LoadBestScoresOnConnection(
      impl_->sessionDatabase);
}

ScoreBestCache
score_repository_detail::LoadBestScoresOnConnection(sqlite3 *db,
                                                    std::string_view schema) {
  profile_database_activity::ReadGuard operation;
  ScoreBestCache cache;
  if (db != nullptr) {
    loadBestChartScores(db, cache, schema);
  }
  return cache;
}

std::uint64_t ScoreRepository::GetRevision() const {
  return gScoreRevision.load(std::memory_order_relaxed);
}

void score_repository_detail::IncrementRevision() {
  gScoreRevision.fetch_add(1, std::memory_order_relaxed);
}

recap::Snapshot ScoreRepository::LoadPlayRecap(recap::Range range, bool session,
    const std::filesystem::path &expectedDatabase) {
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!expectedDatabase.empty() && expectedDatabase != GetResolvedDatabasePathLocked())
    return {.range = range, .error = "Profile changed; reload the recap"};
  if (!EnsureSessionDatabaseLocked()) return {.range = range, .error = "Score storage unavailable"};
  if (session) {
    std::string error;
    const auto resolved = recap::sessionRange(impl_->sessionDatabase, range.end, &error);
    if (!error.empty()) return {.range = range, .error = error};
    if (!resolved) return {.range = range};
    range = *resolved;
  }
  return recap::load(impl_->sessionDatabase, range,
      score_cache_queries::detail::scoreParticipatesInBestExpr("s"),
      score_cache_queries::detail::scoreParticipatesInBestExpr("s", true),
      score_cache_queries::detail::fullComboClearRankExpr("s", {}, true));
}
