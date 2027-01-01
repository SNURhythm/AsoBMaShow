#include "ReplayRepository.h"
#include "ReplayRepositoryInternal.h"

#include "../CanonicalDigest.h"
#include "../ProfileDatabaseActivity.h"
#include "../ir/IrProfileSettings.h"
#include <nlohmann/json.hpp>
#include "SqliteRAII.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ir {

struct IrReconciliationStage {
  explicit IrReconciliationStage(const IrRemoteSnapshotMutation &mutation)
      : snapshot(&mutation), index(mutation.providerId, mutation.serverOrigin,
                                   mutation.scores, mutation.synchronizedAtUnixMillis) {}

  const IrRemoteSnapshotMutation *snapshot;
  IrScoreReconciliationIndex index;
  SqliteConnectionHandle scratch;
  sqlite3 *source = nullptr;
  sqlite3_int64 changes = 0;
  int dataVersion = 0;
  bool ready = false;
  bool replaced = false;

  bool checkVersion(sqlite3 *db, bool capture = false) {
    SqliteStatementHandle version;
    if (prepareSqliteStatement(db, "PRAGMA main.data_version", version) != SQLITE_OK ||
        sqlite3_step(version) != SQLITE_ROW) return false;
    if (capture) {
      source = db;
      changes = sqlite3_total_changes64(db);
      dataVersion = sqlite3_column_int(version, 0);
    }
    return source == db && changes == sqlite3_total_changes64(db) &&
           dataVersion == sqlite3_column_int(version, 0);
  }
};

} // namespace ir

namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaximumGaugeHistoryJsonBytes = 4 * 1024 * 1024;

constexpr const char *kIrRemoteScoreColumns =
    "remote_user_id,game,remote_score_id,remote_chart_id,chart_md5,"
    "chart_sha256,title,artist,difficulty,level,level_number,note_count,score,"
    "lamp_rank,service,time_achieved_ms,time_added_ms,pgreat,great,good,bad,"
    "poor,early_pgreat,late_pgreat,early_great,late_great,early_good,"
    "late_good,early_bad,late_bad,early_poor,late_poor,fast,slow,max_combo,"
    "bad_points,final_gauge,gauge_history_json,random_mode,gauge_mode,"
    "input_device,client,sync_generation";

constexpr std::string_view kReceiptOwnerMatchesOutboxAttempt =
    "(receipt.modern_chart_result_id IS NOT NULL AND EXISTS(SELECT 1 FROM "
    "modern_chart_results result WHERE "
    "result.id=receipt.modern_chart_result_id AND "
    "result.attempt_id=ir_outbox.attempt_id))";

bool validOriginIdentity(std::string_view providerId,
                         std::string_view serverOrigin) {
  const auto normalizedOrigin = ir::normalizeServerOrigin(serverOrigin);
  return ir::isValidProviderId(providerId) && normalizedOrigin &&
         *normalizedOrigin == serverOrigin;
}

bool validRemoteScoreId(std::string_view value) noexcept {
  return !value.empty() && value.size() <= ir::kMaximumIrRemoteScoreIdBytes &&
         std::ranges::none_of(value, [](unsigned char character) {
           return character < 0x20U || character == 0x7fU;
         });
}

bool bindTextView(sqlite3_stmt *statement, int column,
                  std::string_view value) noexcept {
  return sqlite3_bind_text(statement, column, value.data(),
                           static_cast<int>(value.size()),
                           SQLITE_TRANSIENT) == SQLITE_OK;
}

bool columnIs(sqlite3_stmt *stmt, int column, int type) {
  return sqlite3_column_type(stmt, column) == type;
}

bool nullableInteger(sqlite3_stmt *stmt, int column) {
  const int type = sqlite3_column_type(stmt, column);
  return type == SQLITE_NULL || type == SQLITE_INTEGER;
}

bool nullableNumber(sqlite3_stmt *stmt, int column) {
  const int type = sqlite3_column_type(stmt, column);
  return type == SQLITE_NULL || type == SQLITE_INTEGER || type == SQLITE_FLOAT;
}

bool nullableText(sqlite3_stmt *stmt, int column) {
  const int type = sqlite3_column_type(stmt, column);
  return type == SQLITE_NULL || type == SQLITE_TEXT;
}

std::optional<std::int64_t> optionalInteger(sqlite3_stmt *stmt, int column) {
  if (sqlite3_column_type(stmt, column) == SQLITE_NULL) {
    return std::nullopt;
  }
  return sqlite3_column_int64(stmt, column);
}

bool optionalInt(sqlite3_stmt *stmt, int column, std::optional<int> &value) {
  if (sqlite3_column_type(stmt, column) == SQLITE_NULL) {
    value.reset();
    return true;
  }
  const sqlite3_int64 stored = sqlite3_column_int64(stmt, column);
  if (stored < std::numeric_limits<int>::min() ||
      stored > std::numeric_limits<int>::max()) {
    return false;
  }
  value = static_cast<int>(stored);
  return true;
}

std::optional<std::string> optionalText(sqlite3_stmt *stmt, int column) {
  if (sqlite3_column_type(stmt, column) == SQLITE_NULL) {
    return std::nullopt;
  }
  return sqliteColumnString(stmt, column);
}

bool bindOptionalInteger(sqlite3_stmt *stmt, int column,
                         const std::optional<std::int64_t> &value) {
  return value ? sqlite3_bind_int64(stmt, column, *value) == SQLITE_OK
               : sqlite3_bind_null(stmt, column) == SQLITE_OK;
}

bool bindOwnerId(sqlite3_stmt *stmt, int column, int value) {
  return value > 0 ? sqlite3_bind_int(stmt, column, value) == SQLITE_OK
                   : sqlite3_bind_null(stmt, column) == SQLITE_OK;
}

bool bindOptionalInt(sqlite3_stmt *stmt, int column,
                     const std::optional<int> &value) {
  return value ? sqlite3_bind_int(stmt, column, *value) == SQLITE_OK
               : sqlite3_bind_null(stmt, column) == SQLITE_OK;
}

bool bindOptionalFloat(sqlite3_stmt *stmt, int column,
                       const std::optional<float> &value) {
  return value ? sqlite3_bind_double(stmt, column, *value) == SQLITE_OK
               : sqlite3_bind_null(stmt, column) == SQLITE_OK;
}

bool bindOptionalDouble(sqlite3_stmt *stmt, int column,
                        const std::optional<double> &value) {
  return value ? sqlite3_bind_double(stmt, column, *value) == SQLITE_OK
               : sqlite3_bind_null(stmt, column) == SQLITE_OK;
}

bool bindOptionalText(sqlite3_stmt *stmt, int column,
                      const std::optional<std::string> &value) {
  return value ? bindSqliteText(stmt, column, *value)
               : sqlite3_bind_null(stmt, column) == SQLITE_OK;
}

struct SerializedGaugeHistory {
  bool valid = false;
  std::optional<std::string> json;
};

SerializedGaugeHistory
serializeGaugeHistory(const std::vector<std::optional<float>> &history) {
  try {
    if (history.empty()) {
      return {.valid = true};
    }
    Json document = Json::array();
    for (const auto &point : history) {
      if (point) {
        document.push_back(*point);
      } else {
        document.push_back(nullptr);
      }
    }
    std::string encoded = document.dump();
    if (encoded.size() > kMaximumGaugeHistoryJsonBytes) {
      return {};
    }
    return {.valid = true, .json = std::move(encoded)};
  } catch (...) {
    return {};
  }
}

bool decodeGaugeHistory(std::string_view encoded,
                        std::vector<std::optional<float>> &history) {
  try {
    if (encoded.empty() || encoded.size() > kMaximumGaugeHistoryJsonBytes) {
      return false;
    }
    Json document = Json::parse(encoded, nullptr, false);
    if (document.is_discarded() || !document.is_array() || document.empty() ||
        document.size() > ir::kMaximumIrRemoteGaugeHistoryEntries) {
      return false;
    }
    std::vector<std::optional<float>> decoded;
    decoded.reserve(document.size());
    for (const Json &point : document) {
      if (point.is_null()) {
        decoded.push_back(std::nullopt);
        continue;
      }
      if (!point.is_number()) {
        return false;
      }
      const double numeric = point.get<double>();
      const float value = static_cast<float>(numeric);
      if (!std::isfinite(numeric) || !std::isfinite(value) || value < 0.0f ||
          value > 100.0f) {
        return false;
      }
      decoded.push_back(value);
    }
    const auto canonical = serializeGaugeHistory(decoded);
    if (!canonical.valid || !canonical.json || *canonical.json != encoded) {
      return false;
    }
    history = std::move(decoded);
    return true;
  } catch (...) {
    return false;
  }
}

bool decodeRemoteScoreRow(sqlite3_stmt *stmt, ir::IrRemoteScore &score,
                          std::int64_t &generation, std::string &diagnostic) {
  if (!columnIs(stmt, 0, SQLITE_INTEGER) || !columnIs(stmt, 1, SQLITE_TEXT) ||
      !columnIs(stmt, 2, SQLITE_TEXT) || !columnIs(stmt, 3, SQLITE_TEXT) ||
      !columnIs(stmt, 4, SQLITE_TEXT) || !columnIs(stmt, 5, SQLITE_TEXT) ||
      !columnIs(stmt, 6, SQLITE_TEXT) || !columnIs(stmt, 7, SQLITE_TEXT) ||
      !nullableText(stmt, 8) || !nullableText(stmt, 9) ||
      !nullableNumber(stmt, 10) || !columnIs(stmt, 11, SQLITE_INTEGER) ||
      !columnIs(stmt, 12, SQLITE_INTEGER) ||
      !columnIs(stmt, 13, SQLITE_INTEGER) || !columnIs(stmt, 14, SQLITE_TEXT) ||
      !nullableInteger(stmt, 15) || !columnIs(stmt, 16, SQLITE_INTEGER)) {
    diagnostic = "IR remote score row has unexpected SQLite value types";
    return false;
  }
  for (int column = 17; column <= 35; ++column) {
    if (!nullableInteger(stmt, column)) {
      diagnostic = "IR remote score row has unexpected metric value types";
      return false;
    }
  }
  if (!nullableNumber(stmt, 36) || !nullableText(stmt, 37) ||
      !nullableText(stmt, 38) || !nullableText(stmt, 39) ||
      !nullableText(stmt, 40) || !nullableText(stmt, 41) ||
      !columnIs(stmt, 42, SQLITE_INTEGER)) {
    diagnostic = "IR remote score row has unexpected optional value types";
    return false;
  }

  const sqlite3_int64 noteCount = sqlite3_column_int64(stmt, 11);
  const sqlite3_int64 exScore = sqlite3_column_int64(stmt, 12);
  const sqlite3_int64 lampRank = sqlite3_column_int64(stmt, 13);
  if (noteCount < std::numeric_limits<int>::min() ||
      noteCount > std::numeric_limits<int>::max() ||
      exScore < std::numeric_limits<int>::min() ||
      exScore > std::numeric_limits<int>::max() ||
      lampRank < std::numeric_limits<int>::min() ||
      lampRank > std::numeric_limits<int>::max()) {
    diagnostic = "IR remote score row contains an out-of-range integer";
    return false;
  }

  score = {
      .remoteUserId = sqlite3_column_int64(stmt, 0),
      .game = sqliteColumnString(stmt, 1),
      .remoteScoreId = sqliteColumnString(stmt, 2),
      .remoteChartId = sqliteColumnString(stmt, 3),
      .chartMd5 = sqliteColumnString(stmt, 4),
      .chartSha256 = sqliteColumnString(stmt, 5),
      .title = sqliteColumnString(stmt, 6),
      .artist = sqliteColumnString(stmt, 7),
      .service = sqliteColumnString(stmt, 14),
      .difficulty = optionalText(stmt, 8),
      .level = optionalText(stmt, 9),
      .levelNumber = sqlite3_column_type(stmt, 10) == SQLITE_NULL
                         ? std::optional<double>{}
                         : sqlite3_column_double(stmt, 10),
      .noteCount = static_cast<int>(noteCount),
      .score = static_cast<int>(exScore),
      .lampRank = normalizeClearLamp(static_cast<int>(lampRank)),
      .timeAchievedUnixMillis = optionalInteger(stmt, 15),
      .timeAddedUnixMillis = sqlite3_column_int64(stmt, 16),
  };
  if (!optionalInt(stmt, 17, score.judgements.pGreat) ||
      !optionalInt(stmt, 18, score.judgements.great) ||
      !optionalInt(stmt, 19, score.judgements.good) ||
      !optionalInt(stmt, 20, score.judgements.bad) ||
      !optionalInt(stmt, 21, score.judgements.poor) ||
      !optionalInt(stmt, 22, score.timing.earlyPGreat) ||
      !optionalInt(stmt, 23, score.timing.latePGreat) ||
      !optionalInt(stmt, 24, score.timing.earlyGreat) ||
      !optionalInt(stmt, 25, score.timing.lateGreat) ||
      !optionalInt(stmt, 26, score.timing.earlyGood) ||
      !optionalInt(stmt, 27, score.timing.lateGood) ||
      !optionalInt(stmt, 28, score.timing.earlyBad) ||
      !optionalInt(stmt, 29, score.timing.lateBad) ||
      !optionalInt(stmt, 30, score.timing.earlyPoor) ||
      !optionalInt(stmt, 31, score.timing.latePoor) ||
      !optionalInt(stmt, 32, score.fast) ||
      !optionalInt(stmt, 33, score.slow) ||
      !optionalInt(stmt, 34, score.maxCombo) ||
      !optionalInt(stmt, 35, score.badPoints)) {
    diagnostic = "IR remote score row contains an out-of-range metric";
    return false;
  }
  if (sqlite3_column_type(stmt, 36) != SQLITE_NULL) {
    score.finalGauge = static_cast<float>(sqlite3_column_double(stmt, 36));
  }
  if (sqlite3_column_type(stmt, 37) != SQLITE_NULL &&
      !decodeGaugeHistory(sqliteColumnTextView(stmt, 37), score.gaugeHistory)) {
    diagnostic = "IR remote score gauge history is malformed";
    return false;
  }
  score.random = optionalText(stmt, 38);
  score.gauge = optionalText(stmt, 39);
  score.inputDevice = optionalText(stmt, 40);
  score.client = optionalText(stmt, 41);
  generation = sqlite3_column_int64(stmt, 42);

  if (!ir::validateIrRemoteScore(score, diagnostic)) {
    return false;
  }
  if (score.chartMd5.empty() || score.chartSha256.empty()) {
    diagnostic = "IR remote score row is missing a primary chart hash";
    return false;
  }
  if (generation <= 0) {
    diagnostic = "IR remote score row has an invalid generation";
    return false;
  }
  return true;
}

bool validateIdVector(const std::vector<std::int64_t> &values,
                      std::unordered_set<std::int64_t> &unique) {
  if (values.size() > std::numeric_limits<int>::max()) {
    return false;
  }
  for (const std::int64_t value : values) {
    if (value <= 0 || !unique.emplace(value).second) {
      return false;
    }
  }
  return true;
}

struct ValidatedMutation {
  bool valid = false;
  std::vector<std::optional<std::string>> gaugeHistoryJson;
  std::string diagnostic;
};

ValidatedMutation
validateMutation(const ir::IrRemoteSnapshotMutation &mutation) {
  try {
    if (!validOriginIdentity(mutation.providerId, mutation.serverOrigin) ||
        mutation.synchronizedAtUnixMillis <= 0) {
      return {.diagnostic = "IR remote snapshot identity is invalid"};
    }
    std::string diagnostic;
    if (mutation.scores.size() > ir::kMaximumIrRemoteScoreSnapshotEntries) {
      return {.diagnostic = "IR remote score snapshot is oversized"};
    }
    ValidatedMutation result;
    result.gaugeHistoryJson.reserve(mutation.scores.size());
    std::unordered_set<std::string_view> remoteScoreIds;
    remoteScoreIds.reserve(mutation.scores.size());
    for (const auto &score : mutation.scores) {
      if (!ir::validateIrRemoteScore(score, diagnostic)) {
        return {.diagnostic = std::move(diagnostic)};
      }
      if (!remoteScoreIds.emplace(score.remoteScoreId).second) {
        return {.diagnostic =
                    "IR remote score snapshot has duplicate identity"};
      }
      if (score.chartMd5.empty() || score.chartSha256.empty()) {
        return {.diagnostic =
                    "IR remote score persistence requires both chart hashes"};
      }
      auto serialized = serializeGaugeHistory(score.gaugeHistory);
      if (!serialized.valid) {
        return {.diagnostic = "IR remote score gauge history is oversized"};
      }
      result.gaugeHistoryJson.push_back(std::move(serialized.json));
    }

    if (mutation.upsertedReceipts.size() > std::numeric_limits<int>::max()) {
      return {.diagnostic = "IR remote receipt mutation is oversized"};
    }
    std::unordered_set<std::string> receiptOwnerIds;
    std::unordered_set<std::int64_t> upsertedReceiptIds;
    for (const auto &receipt : mutation.upsertedReceipts) {
      ir::IrSubmissionReceipt validated = receipt;
      if (validated.id < 0) {
        return {.diagnostic = "IR remote receipt row ID is invalid"};
      }
      if (validated.id == 0) {
        validated.id = 1;
      } else if (!upsertedReceiptIds.emplace(validated.id).second) {
        return {.diagnostic = "IR remote receipt mutation has duplicate IDs"};
      }
      const std::string ownerKey =
          receipt.replayId > 0
              ? "legacy:" + std::to_string(receipt.replayId)
              : "modern:" + std::to_string(receipt.modernChartResultId);
      if (receipt.providerId != mutation.providerId ||
          receipt.serverOrigin != mutation.serverOrigin ||
          !receiptOwnerIds.emplace(ownerKey).second ||
          !ir::validateIrSubmissionReceipt(validated, diagnostic)) {
        return {.diagnostic = diagnostic.empty()
                                  ? "IR remote receipt mutation is invalid"
                                  : std::move(diagnostic)};
      }
    }

    std::unordered_set<std::int64_t> deletedReceiptIds;
    std::unordered_set<std::int64_t> settledOutboxIds;
    std::unordered_set<std::int64_t> purgedOutboxIds;
    if (!validateIdVector(mutation.deletedReceiptIds, deletedReceiptIds) ||
        !validateIdVector(mutation.settledOutboxRowIds, settledOutboxIds) ||
        !validateIdVector(mutation.purgedSucceededOutboxRowIds,
                          purgedOutboxIds)) {
      return {.diagnostic = "IR remote snapshot row IDs are invalid"};
    }
    if (std::ranges::any_of(
            upsertedReceiptIds,
            [&](std::int64_t id) { return deletedReceiptIds.contains(id); }) ||
        std::ranges::any_of(settledOutboxIds, [&](std::int64_t id) {
          return purgedOutboxIds.contains(id);
        })) {
      return {.diagnostic = "IR remote snapshot row mutations conflict"};
    }
    result.valid = true;
    return result;
  } catch (...) {
    return {.diagnostic = "IR remote snapshot validation failed"};
  }
}

bool bindRemoteScore(sqlite3_stmt *stmt,
                     const ir::IrRemoteSnapshotMutation &mutation,
                     const ir::IrRemoteScore &score,
                     const std::optional<std::string> &gaugeHistoryJson,
                     std::int64_t generation) {
  int column = 1;
  return bindSqliteText(stmt, column++, mutation.providerId) &&
         bindSqliteText(stmt, column++, mutation.serverOrigin) &&
         bindSqliteText(stmt, column++, score.remoteScoreId) &&
         sqlite3_bind_int64(stmt, column++, score.remoteUserId) == SQLITE_OK &&
         bindSqliteText(stmt, column++, score.game) &&
         bindSqliteText(stmt, column++, score.remoteChartId) &&
         bindSqliteText(stmt, column++, score.chartMd5) &&
         bindSqliteText(stmt, column++, score.chartSha256) &&
         bindSqliteText(stmt, column++, score.title) &&
         bindSqliteText(stmt, column++, score.artist) &&
         bindOptionalText(stmt, column++, score.difficulty) &&
         bindOptionalText(stmt, column++, score.level) &&
         bindOptionalDouble(stmt, column++, score.levelNumber) &&
         sqlite3_bind_int(stmt, column++, score.noteCount) == SQLITE_OK &&
         sqlite3_bind_int(stmt, column++, score.score) == SQLITE_OK &&
         sqlite3_bind_int(stmt, column++, normalizeClearLamp(score.lampRank)) == SQLITE_OK &&
         bindSqliteText(stmt, column++, score.service) &&
         bindOptionalInteger(stmt, column++, score.timeAchievedUnixMillis) &&
         sqlite3_bind_int64(stmt, column++, score.timeAddedUnixMillis) ==
             SQLITE_OK &&
         bindOptionalInt(stmt, column++, score.judgements.pGreat) &&
         bindOptionalInt(stmt, column++, score.judgements.great) &&
         bindOptionalInt(stmt, column++, score.judgements.good) &&
         bindOptionalInt(stmt, column++, score.judgements.bad) &&
         bindOptionalInt(stmt, column++, score.judgements.poor) &&
         bindOptionalInt(stmt, column++, score.timing.earlyPGreat) &&
         bindOptionalInt(stmt, column++, score.timing.latePGreat) &&
         bindOptionalInt(stmt, column++, score.timing.earlyGreat) &&
         bindOptionalInt(stmt, column++, score.timing.lateGreat) &&
         bindOptionalInt(stmt, column++, score.timing.earlyGood) &&
         bindOptionalInt(stmt, column++, score.timing.lateGood) &&
         bindOptionalInt(stmt, column++, score.timing.earlyBad) &&
         bindOptionalInt(stmt, column++, score.timing.lateBad) &&
         bindOptionalInt(stmt, column++, score.timing.earlyPoor) &&
         bindOptionalInt(stmt, column++, score.timing.latePoor) &&
         bindOptionalInt(stmt, column++, score.fast) &&
         bindOptionalInt(stmt, column++, score.slow) &&
         bindOptionalInt(stmt, column++, score.maxCombo) &&
         bindOptionalInt(stmt, column++, score.badPoints) &&
         bindOptionalFloat(stmt, column++, score.finalGauge) &&
         bindOptionalText(stmt, column++, gaugeHistoryJson) &&
         bindOptionalText(stmt, column++, score.random) &&
         bindOptionalText(stmt, column++, score.gauge) &&
         bindOptionalText(stmt, column++, score.inputDevice) &&
         bindOptionalText(stmt, column++, score.client) &&
         sqlite3_bind_int64(stmt, column, generation) == SQLITE_OK;
}

// Empty mirrors also need an identity. Older nonempty mirrors carry the
// complete generation on each row and acquire a marker on first sync.
std::optional<std::int64_t> mirrorGeneration(sqlite3 *db, std::string_view provider,
                                              std::string_view origin) {
  bool exists = false;
  if (querySqliteTableExists(db, "ir_remote_mirror_state", exists)) return {};
  if (!exists) return 0;
  SqliteStatementHandle read;
  if (prepareSqliteStatement(db, "SELECT generation FROM ir_remote_mirror_state "
      "WHERE provider_id=? AND server_origin=?", read) != SQLITE_OK ||
      !bindTextView(read, 1, provider) || !bindTextView(read, 2, origin)) return {};
  const int rc = sqlite3_step(read);
  if (rc == SQLITE_DONE) return 0;
  if (rc != SQLITE_ROW || !columnIs(read, 0, SQLITE_INTEGER) ||
      sqlite3_column_int64(read, 0) <= 0) return {};
  return sqlite3_column_int64(read, 0);
}

bool saveMirrorState(sqlite3 *db, const ir::IrRemoteSnapshotMutation &mutation,
                     std::int64_t generation) {
  SqliteStatementHandle write;
  return !executeSqlite(db,
      "CREATE TABLE IF NOT EXISTS ir_remote_mirror_state(provider_id TEXT,server_origin TEXT,"
      "generation INTEGER NOT NULL,synchronized_at_ms INTEGER NOT NULL,"
      "PRIMARY KEY(provider_id,server_origin)) WITHOUT ROWID") &&
      prepareSqliteStatement(db, "INSERT INTO ir_remote_mirror_state VALUES(?,?,?,?) "
          "ON CONFLICT(provider_id,server_origin) DO UPDATE SET generation=excluded.generation,"
          "synchronized_at_ms=excluded.synchronized_at_ms WHERE generation<>excluded.generation "
          "OR synchronized_at_ms<>excluded.synchronized_at_ms", write) == SQLITE_OK &&
      bindSqliteText(write, 1, mutation.providerId) && bindSqliteText(write, 2, mutation.serverOrigin) &&
      sqlite3_bind_int64(write, 3, generation) == SQLITE_OK &&
      sqlite3_bind_int64(write, 4, mutation.synchronizedAtUnixMillis) == SQLITE_OK &&
      sqlite3_step(write) == SQLITE_DONE;
}

bool clearMirrorState(sqlite3 *db, std::string_view provider, std::string_view origin = {}) {
  bool exists = false;
  if (querySqliteTableExists(db, "ir_remote_mirror_state", exists)) return false;
  if (!exists) return true;
  SqliteStatementHandle remove;
  return prepareSqliteStatement(db, origin.empty()
      ? "DELETE FROM ir_remote_mirror_state WHERE provider_id=?"
      : "DELETE FROM ir_remote_mirror_state WHERE provider_id=? AND server_origin=?", remove) == SQLITE_OK &&
      bindTextView(remove, 1, provider) && (origin.empty() || bindTextView(remove, 2, origin)) &&
      sqlite3_step(remove) == SQLITE_DONE;
}

struct MirrorComparison {
  bool identical = true;
  int added = 0;
  int removed = 0;
  std::int64_t generation = 0;
};

std::optional<MirrorComparison>
compareMirror(sqlite3 *db, const ir::IrRemoteSnapshotMutation &mutation) {
  const auto marker = mirrorGeneration(db, mutation.providerId, mutation.serverOrigin);
  if (!marker) return {};
  std::unordered_map<std::string_view, const ir::IrRemoteScore *> incoming;
  incoming.reserve(mutation.scores.size());
  for (const auto &row : mutation.scores) incoming.emplace(row.remoteScoreId, &row);
  SqliteStatementHandle read;
  if (prepareSqliteStatement(db, std::string("SELECT ") + kIrRemoteScoreColumns +
          " FROM ir_remote_scores WHERE provider_id=? AND server_origin=?", read) != SQLITE_OK ||
      !bindSqliteText(read, 1, mutation.providerId) || !bindSqliteText(read, 2, mutation.serverOrigin))
    return {};
  MirrorComparison result{.generation = *marker};
  int rc;
  while ((rc = sqlite3_step(read)) == SQLITE_ROW) {
    if (!columnIs(read, 2, SQLITE_TEXT) || !columnIs(read, 42, SQLITE_INTEGER)) return {};
    const auto generation = sqlite3_column_int64(read, 42);
    if (generation <= 0 || (result.generation && generation != result.generation))
      result.identical = false;
    result.generation = std::max<std::int64_t>(result.generation, generation);
    const auto found = incoming.find(sqliteColumnTextView(read, 2));
    if (found == incoming.end()) {
      ++result.removed;
      result.identical = false;
      continue;
    }
    if (result.identical) {
      ir::IrRemoteScore stored;
      std::int64_t storedGeneration = 0;
      std::string error;
      if (!decodeRemoteScoreRow(read, stored, storedGeneration, error)) {
        result.identical = false;
      } else {
        // Preserve historical aliases without treating them as a content change.
        if (stored.lampRank == normalizeClearLamp(found->second->lampRank))
          stored.lampRank = found->second->lampRank;
        result.identical = stored == *found->second;
      }
    }
    incoming.erase(found);
  }
  if (rc != SQLITE_DONE) return {};
  result.added = static_cast<int>(incoming.size());
  result.identical = result.identical && !result.added && result.generation > 0;
  return result;
}

bool insertRemoteScores(sqlite3 *db,
                        const ir::IrRemoteSnapshotMutation &mutation,
                        const ValidatedMutation &validated,
                        std::int64_t generation) {
  constexpr const char *query =
      "INSERT OR REPLACE INTO ir_remote_scores("
      "provider_id,server_origin,remote_score_id,remote_user_id,game,"
      "remote_chart_id,chart_md5,chart_sha256,title,artist,difficulty,level,"
      "level_number,note_count,score,lamp_rank,service,time_achieved_ms,"
      "time_added_ms,pgreat,great,good,bad,poor,early_pgreat,late_pgreat,"
      "early_great,late_great,early_good,late_good,early_bad,late_bad,"
      "early_poor,late_poor,fast,slow,max_combo,bad_points,final_gauge,"
      "gauge_history_json,random_mode,gauge_mode,input_device,client,"
      "sync_generation) VALUES("
      "?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,?12,?13,?14,?15,?16,?17,"
      "?18,?19,?20,?21,?22,?23,?24,?25,?26,?27,?28,?29,?30,?31,?32,"
      "?33,?34,?35,?36,?37,?38,?39,?40,?41,?42,?43,?44,?45)";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(db, query, statement) != SQLITE_OK) {
    return false;
  }
  for (std::size_t index = 0; index < mutation.scores.size(); ++index) {
    if (sqlite3_reset(statement.get()) != SQLITE_OK ||
        sqlite3_clear_bindings(statement.get()) != SQLITE_OK ||
        !bindRemoteScore(statement.get(), mutation, mutation.scores[index],
                         validated.gaugeHistoryJson[index], generation) ||
        sqlite3_step(statement.get()) != SQLITE_DONE ||
        sqlite3_changes(db) != 1) {
      return false;
    }
  }
  return true;
}

bool deleteOlderRemoteGeneration(sqlite3 *db,
                                 const ir::IrRemoteSnapshotMutation &mutation,
                                 std::int64_t generation) {
  SqliteStatementHandle statement;
  return prepareSqliteStatement(
             db,
             "DELETE FROM ir_remote_scores WHERE provider_id=? AND "
             "server_origin=? AND sync_generation<>?",
             statement) == SQLITE_OK &&
         bindSqliteText(statement.get(), 1, mutation.providerId) &&
         bindSqliteText(statement.get(), 2, mutation.serverOrigin) &&
         sqlite3_bind_int64(statement.get(), 3, generation) == SQLITE_OK &&
         sqlite3_step(statement.get()) == SQLITE_DONE;
}

bool insertReceipt(sqlite3 *db, const ir::IrSubmissionReceipt &receipt) {
  constexpr const char *query =
      "INSERT INTO ir_submission_receipts("
      "provider_id,server_origin,replay_id,modern_chart_result_id,attempt_id,"
      "chart_md5,chart_sha256,remote_user_id,remote_chart_id,remote_score_id,"
      "confirmation_source,observed_in_snapshot,confirmed_at_ms) "
      "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)";
  SqliteStatementHandle statement;
  return prepareSqliteStatement(db, query, statement) == SQLITE_OK &&
         bindSqliteText(statement.get(), 1, receipt.providerId) &&
         bindSqliteText(statement.get(), 2, receipt.serverOrigin) &&
         bindOwnerId(statement.get(), 3, receipt.replayId) &&
         bindOwnerId(statement.get(), 4, receipt.modernChartResultId) &&
         bindSqliteText(statement.get(), 5, receipt.attemptId) &&
         (receipt.chartMd5.empty()
              ? sqlite3_bind_null(statement.get(), 6) == SQLITE_OK
              : bindSqliteText(statement.get(), 6, receipt.chartMd5)) &&
         bindSqliteText(statement.get(), 7, receipt.chartSha256) &&
         bindOptionalInteger(statement.get(), 8, receipt.remoteUserId) &&
         (receipt.remoteChartId.empty()
              ? sqlite3_bind_null(statement.get(), 9) == SQLITE_OK
              : bindSqliteText(statement.get(), 9, receipt.remoteChartId)) &&
         (receipt.remoteScoreId.empty()
              ? sqlite3_bind_null(statement.get(), 10) == SQLITE_OK
              : bindSqliteText(statement.get(), 10, receipt.remoteScoreId)) &&
         sqlite3_bind_int(statement.get(), 11,
                          static_cast<int>(receipt.source)) == SQLITE_OK &&
         sqlite3_bind_int(statement.get(), 12,
                          receipt.observedInSnapshot ? 1 : 0) == SQLITE_OK &&
         sqlite3_bind_int64(statement.get(), 13,
                            receipt.confirmedAtUnixMillis) == SQLITE_OK &&
         sqlite3_step(statement.get()) == SQLITE_DONE &&
         sqlite3_changes(db) == 1;
}

bool updateReceipt(sqlite3 *db, const ir::IrSubmissionReceipt &receipt) {
  constexpr const char *query =
      "UPDATE ir_submission_receipts SET replay_id=?,modern_chart_result_id=?,"
      "attempt_id=?,chart_md5=?,chart_sha256=?,remote_user_id=?,"
      "remote_chart_id=?,remote_score_id=?,confirmation_source=?,"
      "observed_in_snapshot=?,confirmed_at_ms=? WHERE id=? AND provider_id=? "
      "AND server_origin=?";
  SqliteStatementHandle statement;
  return prepareSqliteStatement(db, query, statement) == SQLITE_OK &&
         bindOwnerId(statement.get(), 1, receipt.replayId) &&
         bindOwnerId(statement.get(), 2, receipt.modernChartResultId) &&
         bindSqliteText(statement.get(), 3, receipt.attemptId) &&
         (receipt.chartMd5.empty()
              ? sqlite3_bind_null(statement.get(), 4) == SQLITE_OK
              : bindSqliteText(statement.get(), 4, receipt.chartMd5)) &&
         bindSqliteText(statement.get(), 5, receipt.chartSha256) &&
         bindOptionalInteger(statement.get(), 6, receipt.remoteUserId) &&
         (receipt.remoteChartId.empty()
              ? sqlite3_bind_null(statement.get(), 7) == SQLITE_OK
              : bindSqliteText(statement.get(), 7, receipt.remoteChartId)) &&
         (receipt.remoteScoreId.empty()
              ? sqlite3_bind_null(statement.get(), 8) == SQLITE_OK
              : bindSqliteText(statement.get(), 8, receipt.remoteScoreId)) &&
         sqlite3_bind_int(statement.get(), 9,
                          static_cast<int>(receipt.source)) == SQLITE_OK &&
         sqlite3_bind_int(statement.get(), 10,
                          receipt.observedInSnapshot ? 1 : 0) == SQLITE_OK &&
         sqlite3_bind_int64(statement.get(), 11,
                            receipt.confirmedAtUnixMillis) == SQLITE_OK &&
         sqlite3_bind_int64(statement.get(), 12, receipt.id) == SQLITE_OK &&
         bindSqliteText(statement.get(), 13, receipt.providerId) &&
         bindSqliteText(statement.get(), 14, receipt.serverOrigin) &&
         sqlite3_step(statement.get()) == SQLITE_DONE &&
         sqlite3_changes(db) == 1;
}

bool applyReceiptUpserts(sqlite3 *db,
                         const ir::IrRemoteSnapshotMutation &mutation) {
  return std::ranges::all_of(mutation.upsertedReceipts, [&](const auto &row) {
    return row.id == 0 ? insertReceipt(db, row) : updateReceipt(db, row);
  });
}

bool deleteReceiptIds(sqlite3 *db, const ir::IrRemoteSnapshotMutation &mutation,
                      int &deletedCount) {
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(
          db,
          "DELETE FROM ir_submission_receipts WHERE id=? AND provider_id=? "
          "AND server_origin=?",
          statement) != SQLITE_OK) {
    return false;
  }
  for (const std::int64_t id : mutation.deletedReceiptIds) {
    if (sqlite3_reset(statement.get()) != SQLITE_OK ||
        sqlite3_clear_bindings(statement.get()) != SQLITE_OK ||
        sqlite3_bind_int64(statement.get(), 1, id) != SQLITE_OK ||
        !bindSqliteText(statement.get(), 2, mutation.providerId) ||
        !bindSqliteText(statement.get(), 3, mutation.serverOrigin) ||
        sqlite3_step(statement.get()) != SQLITE_DONE ||
        sqlite3_changes(db) != 1) {
      return false;
    }
    ++deletedCount;
  }
  return true;
}

bool deleteOutboxIds(sqlite3 *db, const ir::IrRemoteSnapshotMutation &mutation,
                     const std::vector<std::int64_t> &rowIds,
                     bool succeededOnly, int &deletedCount) {
  const std::string query =
      succeededOnly
          ? std::string(
                "DELETE FROM ir_outbox WHERE id=? AND provider_id=? AND "
                "state=5 AND EXISTS(SELECT 1 FROM ir_submission_receipts "
                "receipt WHERE receipt.provider_id=? AND "
                "receipt.server_origin=? AND "
                "receipt.attempt_id=ir_outbox.attempt_id AND "
                "receipt.confirmation_source=0 AND ") +
                std::string(kReceiptOwnerMatchesOutboxAttempt) + ")"
          : "DELETE FROM ir_outbox WHERE id=? AND provider_id=? AND state IN "
            "(0,3,4) AND local_result_ready=1 AND (remote_origin IS NULL OR "
            "remote_origin=?) AND EXISTS(SELECT 1 FROM "
            "ir_submission_receipts receipt WHERE receipt.provider_id=? AND "
            "receipt.server_origin=? AND "
            "receipt.attempt_id=ir_outbox.attempt_id)";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(db, query, statement) != SQLITE_OK) {
    return false;
  }
  for (const std::int64_t id : rowIds) {
    if (sqlite3_reset(statement.get()) != SQLITE_OK ||
        sqlite3_clear_bindings(statement.get()) != SQLITE_OK ||
        sqlite3_bind_int64(statement.get(), 1, id) != SQLITE_OK ||
        !bindSqliteText(statement.get(), 2, mutation.providerId) ||
        (!succeededOnly &&
         !bindSqliteText(statement.get(), 3, mutation.serverOrigin)) ||
        !bindSqliteText(statement.get(), succeededOnly ? 3 : 4,
                        mutation.providerId) ||
        !bindSqliteText(statement.get(), succeededOnly ? 4 : 5,
                        mutation.serverOrigin) ||
        sqlite3_step(statement.get()) != SQLITE_DONE ||
        sqlite3_changes(db) != 1) {
      return false;
    }
    ++deletedCount;
  }
  return true;
}

bool deleteNewlyRepresentedOutbox(
    sqlite3 *db, const ir::IrRemoteSnapshotMutation &mutation,
    int &deletedCount) {
  constexpr const char *query =
      "DELETE FROM ir_outbox WHERE provider_id=?1 AND state IN (0,3,4) "
      "AND local_result_ready=1 AND (remote_origin IS NULL OR "
      "remote_origin=?2) AND EXISTS(SELECT 1 FROM ir_submission_receipts "
      "receipt WHERE receipt.provider_id=?1 AND receipt.server_origin=?2 "
      "AND receipt.attempt_id=ir_outbox.attempt_id)";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(db, query, statement) != SQLITE_OK ||
      !bindSqliteText(statement.get(), 1, mutation.providerId) ||
      !bindSqliteText(statement.get(), 2, mutation.serverOrigin) ||
      sqlite3_step(statement.get()) != SQLITE_DONE) {
    return false;
  }
  deletedCount += sqlite3_changes(db);
  return true;
}

std::optional<int>
countAmbiguousReceipts(sqlite3 *db,
                       const ir::IrRemoteSnapshotMutation &mutation) {
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(
          db,
          "SELECT COUNT(*) FROM ir_submission_receipts WHERE provider_id=? "
          "AND server_origin=? AND observed_in_snapshot=0",
          statement) != SQLITE_OK ||
      !bindSqliteText(statement.get(), 1, mutation.providerId) ||
      !bindSqliteText(statement.get(), 2, mutation.serverOrigin) ||
      sqlite3_step(statement.get()) != SQLITE_ROW ||
      !columnIs(statement.get(), 0, SQLITE_INTEGER)) {
    return std::nullopt;
  }
  const sqlite3_int64 count = sqlite3_column_int64(statement.get(), 0);
  if (count < 0 || count > std::numeric_limits<int>::max() ||
      sqlite3_step(statement.get()) != SQLITE_DONE) {
    return std::nullopt;
  }
  return static_cast<int>(count);
}

bool replaceRemoteScoreMirror(
    sqlite3 *database, const ir::IrRemoteSnapshotMutation &mutation,
    const ValidatedMutation &validated,
    ir::IrRemoteSnapshotApplyOutcome &outcome) {
  const auto previous = compareMirror(database, mutation);
  if (!previous) {
    outcome.diagnostic = "could not inspect the previous IR remote mirror";
    return false;
  }
  auto generation = previous->generation;
  if (!previous->identical) {
    if (generation == std::numeric_limits<std::int64_t>::max()) {
      outcome.diagnostic = "could not select an IR remote mirror generation";
      return false;
    }
    generation = std::max(mutation.synchronizedAtUnixMillis, generation + 1);
    if (!insertRemoteScores(database, mutation, validated, generation) ||
        !deleteOlderRemoteGeneration(database, mutation, generation)) {
      outcome.diagnostic = "could not replace the IR remote score mirror";
      return false;
    }
  }
  if (!saveMirrorState(database, mutation, generation)) {
    outcome.diagnostic = "could not record the remote mirror generation";
    return false;
  }
  outcome.remoteScoreCount = static_cast<int>(mutation.scores.size());
  outcome.remoteScoresAdded = previous->added;
  outcome.remoteScoresRemoved = previous->removed;
  outcome.syncGeneration = generation;
  return true;
}

bool remoteScoreMirrorMatches(
    sqlite3 *database, const ir::IrRemoteSnapshotMutation &mutation,
    std::int64_t expectedSyncGeneration) {
  const auto previous = compareMirror(database, mutation);
  return previous && previous->identical && previous->generation == expectedSyncGeneration;
}

bool applyStagedBookkeeping(sqlite3 *db, const ir::IrReconciliationStage &stage,
                            ir::IrRemoteSnapshotApplyOutcome &outcome) {
  SqliteStatementHandle read;
  if (prepareSqliteStatement(stage.scratch.get(),
      "SELECT * FROM staged WHERE confirmed IS NOT NULL OR erase OR settle OR purge ORDER BY result",
      read) != SQLITE_OK) return false;
  ir::IrRemoteSnapshotMutation page{.providerId = stage.snapshot->providerId,
                                     .serverOrigin = stage.snapshot->serverOrigin};
  int rc = SQLITE_ROW;
  while (rc == SQLITE_ROW) {
    page.upsertedReceipts.clear();
    page.deletedReceiptIds.clear();
    page.settledOutboxRowIds.clear();
    page.purgedSucceededOutboxRowIds.clear();
    for (std::size_t i = 0; i < ir::kDefaultIrUploadSourcePageRows; ++i) {
      rc = sqlite3_step(read);
      if (rc == SQLITE_DONE) break;
      if (rc != SQLITE_ROW) return false;
      if (sqlite3_column_int(read, 4)) page.deletedReceiptIds.push_back(sqlite3_column_int64(read, 3));
      if (sqlite3_column_int(read, 5)) page.settledOutboxRowIds.push_back(sqlite3_column_int64(read, 2));
      if (sqlite3_column_int(read, 6)) page.purgedSucceededOutboxRowIds.push_back(sqlite3_column_int64(read, 2));
      if (columnIs(read, 14, SQLITE_NULL)) continue;
      page.upsertedReceipts.push_back({
          .id = sqlite3_column_int64(read, 3),
          .providerId = page.providerId, .serverOrigin = page.serverOrigin,
          .modernChartResultId = sqlite3_column_int(read, 0),
          .attemptId = sqliteColumnString(read, 1),
          .chartMd5 = sqliteColumnString(read, 7), .chartSha256 = sqliteColumnString(read, 8),
          .remoteUserId = optionalInteger(read, 9), .remoteChartId = sqliteColumnString(read, 10),
          .remoteScoreId = sqliteColumnString(read, 11),
          .source = static_cast<ir::IrReceiptConfirmationSource>(sqlite3_column_int(read, 12)),
          .observedInSnapshot = sqlite3_column_int(read, 13) != 0,
          .confirmedAtUnixMillis = sqlite3_column_int64(read, 14),
      });
    }
    if (!applyReceiptUpserts(db, page) ||
        !deleteOutboxIds(db, page, page.purgedSucceededOutboxRowIds, true, outcome.outboxRowsSettled) ||
        !deleteReceiptIds(db, page, outcome.receiptsDeleted) ||
        !deleteOutboxIds(db, page, page.settledOutboxRowIds, false, outcome.outboxRowsSettled))
      return false;
    outcome.receiptsUpserted += static_cast<int>(page.upsertedReceipts.size());
  }
  const auto ambiguous = countAmbiguousReceipts(db, page);
  if (!ambiguous) return false;
  outcome.ambiguousReceiptsPreserved = *ambiguous;
  return true;
}

bool applyRemoteSnapshotBookkeeping(
    sqlite3 *database, const ir::IrRemoteSnapshotMutation &mutation,
    ir::IrRemoteSnapshotApplyOutcome &outcome) {
  if (!applyReceiptUpserts(database, mutation)) {
    outcome.diagnostic = "could not upsert IR snapshot receipts";
    return false;
  }
  int outboxRowsSettled = 0;
  if (!deleteOutboxIds(database, mutation,
                       mutation.purgedSucceededOutboxRowIds, true,
                       outboxRowsSettled)) {
    outcome.diagnostic = "could not purge represented IR outbox work";
    return false;
  }
  int receiptsDeleted = 0;
  if (!deleteReceiptIds(database, mutation, receiptsDeleted)) {
    outcome.diagnostic = "could not delete stale IR snapshot receipts";
    return false;
  }
  if (!deleteOutboxIds(database, mutation, mutation.settledOutboxRowIds, false,
                       outboxRowsSettled) ||
      !deleteNewlyRepresentedOutbox(database, mutation,
                                    outboxRowsSettled)) {
    outcome.diagnostic = "could not settle represented IR outbox work";
    return false;
  }
  const auto ambiguous = countAmbiguousReceipts(database, mutation);
  if (!ambiguous) {
    outcome.diagnostic = "could not count ambiguous IR receipts";
    return false;
  }
  outcome.receiptsUpserted =
      static_cast<int>(mutation.upsertedReceipts.size());
  outcome.receiptsDeleted = receiptsDeleted;
  outcome.outboxRowsSettled = outboxRowsSettled;
  outcome.ambiguousReceiptsPreserved = *ambiguous;
  return true;
}

ir::IrOutboxMutationOutcome invalidClearIdentity() {
  return {.status = ir::IrOutboxMutationStatus::Invalid,
          .diagnostic = "IR account evidence identity is invalid"};
}

} // namespace

ir::IrRemoteSnapshotApplyOutcome ReplayRepository::ApplyIrRemoteSnapshot(
    const ir::IrRemoteSnapshotMutation &mutation) {
  const ValidatedMutation validated = validateMutation(mutation);
  if (!validated.valid) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::Invalid,
            .diagnostic = ir::sanitizeDiagnostic(validated.diagnostic)};
  }

  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  sqlite3 *database = impl_->sessionDatabase;
  std::string transactionError;
  SqliteTransactionHandle transaction(database, "BEGIN IMMEDIATE TRANSACTION",
                                      transactionError);
  if (!transaction.active()) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "could not start IR remote snapshot transaction"};
  }
  ir::IrRemoteSnapshotApplyOutcome outcome;
  if (!replaceRemoteScoreMirror(database, mutation, validated, outcome) ||
      !applyRemoteSnapshotBookkeeping(database, mutation, outcome)) {
    return outcome;
  }
  if (!transaction.commit(transactionError)) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "could not commit the IR remote snapshot"};
  }
  outcome.status = ir::IrRemoteSnapshotApplyOutcome::Status::Applied;
  return outcome;
}

std::shared_ptr<ir::IrReconciliationStage>
ReplayRepository::BeginIrReconciliation(const ir::IrRemoteSnapshotMutation &mutation) {
  auto stage = std::make_shared<ir::IrReconciliationStage>(mutation);
  if (stage->index.planPage({}).status != ir::IrScoreReconciliationPlan::Status::Planned)
    return {};
  // An unnamed SQLite DB is private and deleted on close. Keep only this
  // page and a small page cache in memory even for a long offline history.
  sqlite3 *raw = nullptr;
  const int rc = sqlite3_open_v2("", &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE |
      SQLITE_OPEN_PRIVATECACHE, nullptr);
  stage->scratch.reset(raw);
  if (rc != SQLITE_OK || sqlite3_exec(raw,
      "PRAGMA cache_size=-2048; BEGIN;"
      "CREATE TABLE staged(result INTEGER PRIMARY KEY,attempt TEXT UNIQUE,"
      "outbox INTEGER UNIQUE,receipt INTEGER UNIQUE,erase INTEGER,settle INTEGER,"
      "purge INTEGER,md5 TEXT,sha TEXT,user INTEGER,chart TEXT,score TEXT,"
      "source INTEGER,observed INTEGER,confirmed INTEGER)",
      nullptr, nullptr, nullptr) != SQLITE_OK) return {};

  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked() || !stage->checkVersion(impl_->sessionDatabase, true))
    return {};
  return stage;
}

bool ReplayRepository::StageIrReconciliationPage(
    ir::IrReconciliationStage &stage, std::span<const ir::IrLocalReceiptCandidate> rows,
    std::string &diagnostic) {
  stage.ready = false;
  if (stage.replaced || rows.size() > ir::kDefaultIrUploadSourcePageRows) return false;
  const auto plan = stage.index.planPage(rows);
  if (plan.status != ir::IrScoreReconciliationPlan::Status::Planned) {
    diagnostic = plan.diagnostic;
    return false;
  }
  SqliteStatementHandle insert;
  if (prepareSqliteStatement(stage.scratch.get(),
      "INSERT INTO staged VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", insert) != SQLITE_OK)
    return false;
  for (const auto &row : rows) {
    const auto id = row.currentReceipt ? std::optional(row.currentReceipt->id) : std::nullopt;
    const auto selected = [](const auto &ids, const auto &value) {
      return value && std::ranges::binary_search(ids, *value);
    };
    if (sqlite3_reset(insert) != SQLITE_OK || sqlite3_clear_bindings(insert) != SQLITE_OK ||
        sqlite3_bind_int(insert, 1, row.modernChartResultId) != SQLITE_OK ||
        !bindSqliteText(insert, 2, row.attemptId) ||
        !bindOptionalInteger(insert, 3, row.outboxRowId) ||
        !bindOptionalInteger(insert, 4, id) ||
        sqlite3_bind_int(insert, 5, selected(plan.deletedReceiptIds, id)) != SQLITE_OK ||
        sqlite3_bind_int(insert, 6, selected(plan.settledOutboxRowIds, row.outboxRowId)) != SQLITE_OK ||
        sqlite3_bind_int(insert, 7, selected(plan.purgedSucceededOutboxRowIds, row.outboxRowId)) != SQLITE_OK)
      return false;
    const auto receipt = std::ranges::lower_bound(plan.upsertedReceipts, row.modernChartResultId,
                                                  {}, &ir::IrSubmissionReceipt::modernChartResultId);
    if (receipt != plan.upsertedReceipts.end() && receipt->modernChartResultId == row.modernChartResultId) {
      auto validated = *receipt;
      if (!validated.id) validated.id = 1;
      if (!ir::validateIrSubmissionReceipt(validated, diagnostic) ||
          !bindSqliteText(insert, 8, receipt->chartMd5) ||
          !bindSqliteText(insert, 9, receipt->chartSha256) ||
          !bindOptionalInteger(insert, 10, receipt->remoteUserId) ||
          !bindSqliteText(insert, 11, receipt->remoteChartId) ||
          !bindSqliteText(insert, 12, receipt->remoteScoreId) ||
          sqlite3_bind_int(insert, 13, static_cast<int>(receipt->source)) != SQLITE_OK ||
          sqlite3_bind_int(insert, 14, receipt->observedInSnapshot) != SQLITE_OK ||
          sqlite3_bind_int64(insert, 15, receipt->confirmedAtUnixMillis) != SQLITE_OK)
        return false;
    }
    if (sqlite3_step(insert) != SQLITE_DONE) {
      diagnostic = sqlite3_errcode(stage.scratch.get()) == SQLITE_CONSTRAINT
          ? "IR reconciliation local identities are duplicated"
          : "Could not stage IR reconciliation";
      return false;
    }
  }
  stage.ready = true;
  return true;
}

ir::IrRemoteSnapshotApplyOutcome ReplayRepository::ReplaceIrRemoteScoreMirror(
    const ir::IrRemoteSnapshotMutation &mutation, ir::IrReconciliationStage *stage) {
  const ValidatedMutation validated = validateMutation(mutation);
  if (!validated.valid) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::Invalid,
            .diagnostic = ir::sanitizeDiagnostic(validated.diagnostic)};
  }

  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  sqlite3 *database = impl_->sessionDatabase;
  std::string transactionError;
  SqliteTransactionHandle transaction(database, "BEGIN IMMEDIATE TRANSACTION",
                                      transactionError);
  if (!transaction.active()) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "could not start IR remote mirror transaction"};
  }

  ir::IrRemoteSnapshotApplyOutcome outcome;
  if (stage && (stage->snapshot != &mutation || !stage->ready || stage->replaced ||
                !stage->checkVersion(database))) {
    return {.diagnostic = "Local IR history changed during reconciliation"};
  }
  if (!replaceRemoteScoreMirror(database, mutation, validated, outcome) ||
      (stage && !stage->checkVersion(database, true))) {
    return outcome;
  }
  if (!transaction.commit(transactionError)) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "could not commit the IR remote score mirror"};
  }
  if (stage) stage->replaced = true;
  outcome.status = ir::IrRemoteSnapshotApplyOutcome::Status::Applied;
  return outcome;
}

ir::IrRemoteSnapshotApplyOutcome ReplayRepository::FinalizeIrRemoteSnapshot(
    const ir::IrRemoteSnapshotMutation &mutation,
    std::int64_t expectedSyncGeneration, ir::IrReconciliationStage *stage) {
  const ValidatedMutation validated = validateMutation(mutation);
  if (!validated.valid || expectedSyncGeneration <= 0) {
    return {
        .status = ir::IrRemoteSnapshotApplyOutcome::Status::Invalid,
        .diagnostic = ir::sanitizeDiagnostic(
            validated.valid ? "IR remote snapshot generation is invalid"
                            : validated.diagnostic),
    };
  }

  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  sqlite3 *database = impl_->sessionDatabase;
  std::string transactionError;
  SqliteTransactionHandle transaction(database, "BEGIN IMMEDIATE TRANSACTION",
                                      transactionError);
  if (!transaction.active()) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "could not start IR snapshot finalization"};
  }
  if ((stage && (stage->snapshot != &mutation || !stage->ready || !stage->replaced ||
                 !stage->checkVersion(database))) ||
      !remoteScoreMirrorMatches(database, mutation, expectedSyncGeneration)) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic =
                "IR remote score mirror changed before finalization"};
  }

  ir::IrRemoteSnapshotApplyOutcome outcome{
      .remoteScoreCount = static_cast<int>(mutation.scores.size()),
      .syncGeneration = expectedSyncGeneration,
  };
  if (stage) {
    // Only validated rows can settle outbox work. A broad sweep would also
    // remove omitted rows or historical receipts with contradictory proofs.
    if (!applyStagedBookkeeping(database, *stage, outcome))
      return {.diagnostic = "Could not finalize staged IR reconciliation"};
  } else if (!applyRemoteSnapshotBookkeeping(database, mutation, outcome)) {
    return outcome;
  }
  if (!transaction.commit(transactionError)) {
    return {.status = ir::IrRemoteSnapshotApplyOutcome::Status::StorageFailure,
            .diagnostic = "could not commit IR snapshot finalization"};
  }
  outcome.status = ir::IrRemoteSnapshotApplyOutcome::Status::Applied;
  return outcome;
}

ir::IrRemoteScoreMirrorStateOutcome
ReplayRepository::LoadIrRemoteScoreMirrorState(
    std::string_view providerId, std::string_view serverOrigin) {
  if (!validOriginIdentity(providerId, serverOrigin)) {
    return {.status = ir::IrRemoteScoreMirrorStateOutcome::Status::Invalid,
            .diagnostic = "IR remote score mirror identity is invalid"};
  }
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {
        .status = ir::IrRemoteScoreMirrorStateOutcome::Status::StorageFailure,
        .diagnostic = "replay storage is unavailable"};
  }

  SqliteStatementHandle statement;
  constexpr const char *query =
      "SELECT COUNT(*), COALESCE(MIN(sync_generation),0), "
      "COALESCE(MAX(sync_generation),0) FROM ir_remote_scores WHERE "
      "provider_id=? AND server_origin=?";
  if (prepareSqliteStatement(impl_->sessionDatabase, query, statement) !=
          SQLITE_OK ||
      !bindSqliteText(statement.get(), 1, std::string(providerId)) ||
      !bindSqliteText(statement.get(), 2, std::string(serverOrigin)) ||
      sqlite3_step(statement.get()) != SQLITE_ROW ||
      !columnIs(statement.get(), 0, SQLITE_INTEGER) ||
      !columnIs(statement.get(), 1, SQLITE_INTEGER) ||
      !columnIs(statement.get(), 2, SQLITE_INTEGER)) {
    return {
        .status = ir::IrRemoteScoreMirrorStateOutcome::Status::StorageFailure,
        .diagnostic = "could not read IR remote score mirror state"};
  }
  const sqlite3_int64 count = sqlite3_column_int64(statement.get(), 0);
  const sqlite3_int64 minimum = sqlite3_column_int64(statement.get(), 1);
  const sqlite3_int64 maximum = sqlite3_column_int64(statement.get(), 2);
  if (sqlite3_step(statement.get()) != SQLITE_DONE || count < 0 ||
      static_cast<std::uint64_t>(count) >
          std::numeric_limits<std::size_t>::max()) {
    return {
        .status = ir::IrRemoteScoreMirrorStateOutcome::Status::StorageFailure,
        .diagnostic = "IR remote score mirror state is out of range"};
  }
  if (count > 0 && (minimum <= 0 || minimum != maximum)) {
    return {.status = ir::IrRemoteScoreMirrorStateOutcome::Status::Invalid,
            .diagnostic =
                "IR remote score mirror has inconsistent generations"};
  }
  const auto generation = count ? std::optional<std::int64_t>(maximum) :
      mirrorGeneration(impl_->sessionDatabase, providerId, serverOrigin);
  if (!generation) return {.diagnostic = "could not read IR mirror generation"};
  return {.status = ir::IrRemoteScoreMirrorStateOutcome::Status::Loaded,
          .syncGeneration = *generation,
          .scoreCount = static_cast<std::size_t>(count)};
}

ir::IrRemoteScoreReadOutcome
ReplayRepository::ListIrRemoteScores(std::string_view providerId,
                                     std::string_view serverOrigin) {
  if (!validOriginIdentity(providerId, serverOrigin)) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
            .diagnostic = "IR remote score identity is invalid"};
  }
  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  const std::string query =
      std::string("SELECT ") + kIrRemoteScoreColumns +
      " FROM ir_remote_scores WHERE provider_id=? AND server_origin=? "
      "ORDER BY remote_score_id";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(impl_->sessionDatabase, query, statement) !=
          SQLITE_OK ||
      sqlite3_bind_text(statement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(statement.get(), 2, serverOrigin.data(),
                        static_cast<int>(serverOrigin.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::StorageFailure,
            .diagnostic = "could not prepare the IR remote score read"};
  }

  std::vector<ir::IrRemoteScore> result;
  std::optional<std::int64_t> expectedGeneration;
  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(statement.get())) == SQLITE_ROW) {
    if (result.size() >= ir::kMaximumIrRemoteScoreSnapshotEntries) {
      SDL_Log("IR remote score mirror exceeds its model bound");
      return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
              .diagnostic = "IR remote score mirror exceeds its model bound"};
    }
    ir::IrRemoteScore score;
    std::int64_t generation = 0;
    std::string diagnostic;
    if (!decodeRemoteScoreRow(statement.get(), score, generation, diagnostic)) {
      SDL_Log("Rejecting malformed IR remote score mirror row: %s",
              diagnostic.c_str());
      return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
              .diagnostic = ir::sanitizeDiagnostic(diagnostic)};
    }
    if (expectedGeneration && *expectedGeneration != generation) {
      SDL_Log("Rejecting IR remote score mirror with mixed generations");
      return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
              .diagnostic =
                  "IR remote score mirror has mixed generations"};
    }
    expectedGeneration = generation;
    result.push_back(std::move(score));
  }
  if (rc != SQLITE_DONE) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::StorageFailure,
            .diagnostic = "could not read the IR remote score mirror"};
  }
  return {.status = ir::IrRemoteScoreReadOutcome::Status::Loaded,
          .scores = std::move(result)};
}

ir::IrRemoteScoreReadOutcome ReplayRepository::ListIrRemoteScoresForChart(
    std::string_view providerId, std::string_view serverOrigin,
    std::string_view chartMd5, std::string_view chartSha256) {
  const bool shaAvailable = !chartSha256.empty();
  if (!validOriginIdentity(providerId, serverOrigin) ||
      (shaAvailable &&
       !canonical_digest::isCanonicalLowerHex(chartSha256, 64)) ||
      (!chartMd5.empty() &&
       !canonical_digest::isCanonicalLowerHex(chartMd5, 32)) ||
      (!shaAvailable && chartMd5.empty())) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
            .diagnostic = "IR remote chart score identity is invalid"};
  }

  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }

  const char *hashColumn = shaAvailable ? "chart_sha256" : "chart_md5";
  const std::string query =
      std::string("SELECT ") + kIrRemoteScoreColumns +
      " FROM ir_remote_scores WHERE provider_id=? AND server_origin=? AND " +
      hashColumn +
      "=? ORDER BY COALESCE(time_achieved_ms,time_added_ms) DESC,"
      "time_added_ms DESC,remote_score_id ASC LIMIT ?";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(impl_->sessionDatabase, query, statement) !=
          SQLITE_OK ||
      !bindTextView(statement.get(), 1, providerId) ||
      !bindTextView(statement.get(), 2, serverOrigin) ||
      !bindTextView(statement.get(), 3,
                    shaAvailable ? chartSha256 : chartMd5) ||
      sqlite3_bind_int64(
          statement.get(), 4,
          static_cast<sqlite3_int64>(ir::kMaximumIrRemoteScoresPerChart + 1)) !=
          SQLITE_OK) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::StorageFailure,
            .diagnostic = "could not prepare the IR remote chart score read"};
  }

  std::vector<ir::IrRemoteScore> result;
  result.reserve(ir::kMaximumIrRemoteScoresPerChart);
  std::optional<std::int64_t> expectedGeneration;
  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(statement.get())) == SQLITE_ROW) {
    if (result.size() >= ir::kMaximumIrRemoteScoresPerChart) {
      SDL_Log("IR remote chart score list exceeds its model bound");
      return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
              .diagnostic =
                  "IR remote chart score list exceeds its model bound"};
    }
    ir::IrRemoteScore score;
    std::int64_t generation = 0;
    std::string diagnostic;
    if (!decodeRemoteScoreRow(statement.get(), score, generation,
                              diagnostic)) {
      SDL_Log("Rejecting malformed IR remote chart score row: %s",
              diagnostic.c_str());
      return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
              .diagnostic = ir::sanitizeDiagnostic(diagnostic)};
    }
    if (expectedGeneration && *expectedGeneration != generation) {
      SDL_Log("Rejecting IR remote chart scores with mixed generations");
      return {.status = ir::IrRemoteScoreReadOutcome::Status::Invalid,
              .diagnostic =
                  "IR remote chart score list has mixed generations"};
    }
    expectedGeneration = generation;
    result.push_back(std::move(score));
  }
  if (rc != SQLITE_DONE) {
    return {.status = ir::IrRemoteScoreReadOutcome::Status::StorageFailure,
            .diagnostic = "could not read the IR remote chart scores"};
  }
  return {.status = ir::IrRemoteScoreReadOutcome::Status::Loaded,
          .scores = std::move(result)};
}

ir::IrRemoteScoreLookupOutcome ReplayRepository::LoadIrRemoteScore(
    std::string_view providerId, std::string_view serverOrigin,
    std::string_view remoteScoreId) {
  if (!validOriginIdentity(providerId, serverOrigin) ||
      !validRemoteScoreId(remoteScoreId)) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::Invalid,
            .diagnostic = "IR remote score lookup identity is invalid"};
  }

  profile_database_activity::ReadGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }

  const std::string query =
      std::string("SELECT ") + kIrRemoteScoreColumns +
      " FROM ir_remote_scores WHERE provider_id=? AND server_origin=? AND "
      "remote_score_id=? LIMIT 2";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(impl_->sessionDatabase, query, statement) !=
          SQLITE_OK ||
      !bindTextView(statement.get(), 1, providerId) ||
      !bindTextView(statement.get(), 2, serverOrigin) ||
      !bindTextView(statement.get(), 3, remoteScoreId)) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::StorageFailure,
            .diagnostic = "could not prepare the IR remote score lookup"};
  }

  int rc = sqlite3_step(statement.get());
  if (rc == SQLITE_DONE) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::NotFound};
  }
  if (rc != SQLITE_ROW) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::StorageFailure,
            .diagnostic = "could not read the IR remote score"};
  }

  ir::IrRemoteScore score;
  std::int64_t generation = 0;
  std::string diagnostic;
  if (!decodeRemoteScoreRow(statement.get(), score, generation, diagnostic)) {
    SDL_Log("Rejecting malformed exact IR remote score row: %s",
            diagnostic.c_str());
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::Invalid,
            .diagnostic = ir::sanitizeDiagnostic(diagnostic)};
  }
  rc = sqlite3_step(statement.get());
  if (rc == SQLITE_ROW) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::Invalid,
            .diagnostic = "IR remote score lookup identity is ambiguous"};
  }
  if (rc != SQLITE_DONE) {
    return {.status = ir::IrRemoteScoreLookupOutcome::Status::StorageFailure,
            .diagnostic = "could not finish the IR remote score lookup"};
  }
  return {.status = ir::IrRemoteScoreLookupOutcome::Status::Loaded,
          .score = std::move(score)};
}

ir::IrOutboxMutationOutcome
ReplayRepository::ClearIrRemoteScores(std::string_view providerId,
                                      std::string_view serverOrigin) {
  if (!validOriginIdentity(providerId, serverOrigin)) {
    return invalidClearIdentity();
  }
  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  std::string transactionError;
  SqliteTransactionHandle transaction(
      impl_->sessionDatabase, "BEGIN IMMEDIATE TRANSACTION", transactionError);
  if (!transaction.active()) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not start IR remote score clear"};
  }
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(
          impl_->sessionDatabase,
          "DELETE FROM ir_remote_scores WHERE provider_id=? AND "
          "server_origin=?",
          statement) != SQLITE_OK ||
      sqlite3_bind_text(statement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(statement.get(), 2, serverOrigin.data(),
                        static_cast<int>(serverOrigin.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(statement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not clear IR remote scores"};
  }
  const std::size_t affectedRows = static_cast<std::size_t>(
      std::max(0, sqlite3_changes(impl_->sessionDatabase)));
  if (!clearMirrorState(impl_->sessionDatabase, providerId, serverOrigin) || !transaction.commit(transactionError)) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not commit IR remote score clear"};
  }
  return {.status = affectedRows == 0 ? ir::IrOutboxMutationStatus::NotFound
                                      : ir::IrOutboxMutationStatus::Updated,
          .affectedRows = affectedRows};
}

ir::IrOutboxMutationOutcome
ReplayRepository::ClearIrAccountEvidence(std::string_view providerId,
                                         std::string_view serverOrigin) {
  if (!validOriginIdentity(providerId, serverOrigin)) {
    return invalidClearIdentity();
  }
  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  sqlite3 *database = impl_->sessionDatabase;
  std::string transactionError;
  SqliteTransactionHandle transaction(database, "BEGIN IMMEDIATE TRANSACTION",
                                      transactionError);
  if (!transaction.active()) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not start IR account evidence clear"};
  }

  std::size_t affectedRows = 0;
  SqliteStatementHandle outboxStatement;
  const std::string outboxQuery =
      std::string(
          "DELETE FROM ir_outbox WHERE provider_id=? AND state=5 AND EXISTS("
          "SELECT 1 FROM ir_submission_receipts receipt WHERE "
          "receipt.provider_id=? AND receipt.server_origin=? AND "
          "receipt.attempt_id=ir_outbox.attempt_id AND "
          "receipt.confirmation_source=0 AND ") +
      std::string(kReceiptOwnerMatchesOutboxAttempt) + ")";
  if (prepareSqliteStatement(database, outboxQuery, outboxStatement) !=
          SQLITE_OK ||
      sqlite3_bind_text(outboxStatement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(outboxStatement.get(), 2, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(outboxStatement.get(), 3, serverOrigin.data(),
                        static_cast<int>(serverOrigin.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(outboxStatement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not clear receipt-backed IR outbox rows"};
  }
  affectedRows +=
      static_cast<std::size_t>(std::max(0, sqlite3_changes(database)));

  SqliteStatementHandle receiptStatement;
  if (prepareSqliteStatement(
          database,
          "DELETE FROM ir_submission_receipts WHERE provider_id=? AND "
          "server_origin=?",
          receiptStatement) != SQLITE_OK ||
      sqlite3_bind_text(receiptStatement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(receiptStatement.get(), 2, serverOrigin.data(),
                        static_cast<int>(serverOrigin.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(receiptStatement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not clear IR submission receipts"};
  }
  affectedRows +=
      static_cast<std::size_t>(std::max(0, sqlite3_changes(database)));

  SqliteStatementHandle remoteStatement;
  if (prepareSqliteStatement(
          database,
          "DELETE FROM ir_remote_scores WHERE provider_id=? AND "
          "server_origin=?",
          remoteStatement) != SQLITE_OK ||
      sqlite3_bind_text(remoteStatement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(remoteStatement.get(), 2, serverOrigin.data(),
                        static_cast<int>(serverOrigin.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(remoteStatement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not clear IR remote scores"};
  }
  affectedRows +=
      static_cast<std::size_t>(std::max(0, sqlite3_changes(database)));

  if (!clearMirrorState(database, providerId, serverOrigin) || !transaction.commit(transactionError)) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not commit IR account evidence clear"};
  }
  return {.status = affectedRows == 0 ? ir::IrOutboxMutationStatus::NotFound
                                      : ir::IrOutboxMutationStatus::Updated,
          .affectedRows = affectedRows};
}

ir::IrOutboxMutationOutcome ReplayRepository::ClearIrProviderAccountEvidence(
    std::string_view providerId) {
  if (!ir::isValidProviderId(providerId)) {
    return invalidClearIdentity();
  }
  profile_database_activity::WriteGuard operation;
  std::lock_guard lock(impl_->sessionMutex);
  if (!EnsureSessionDatabaseLocked()) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "replay storage is unavailable"};
  }
  sqlite3 *database = impl_->sessionDatabase;
  std::string transactionError;
  SqliteTransactionHandle transaction(database, "BEGIN IMMEDIATE TRANSACTION",
                                      transactionError);
  if (!transaction.active()) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic =
                "could not start provider IR account evidence clear"};
  }

  std::size_t affectedRows = 0;
  SqliteStatementHandle outboxStatement;
  const std::string outboxQuery =
      std::string(
          "DELETE FROM ir_outbox WHERE provider_id=? AND state=5 AND EXISTS("
          "SELECT 1 FROM ir_submission_receipts receipt WHERE "
          "receipt.provider_id=? AND "
          "receipt.attempt_id=ir_outbox.attempt_id AND "
          "receipt.confirmation_source=0 AND ") +
      std::string(kReceiptOwnerMatchesOutboxAttempt) + ")";
  if (prepareSqliteStatement(database, outboxQuery, outboxStatement) !=
          SQLITE_OK ||
      sqlite3_bind_text(outboxStatement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_bind_text(outboxStatement.get(), 2, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(outboxStatement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic =
                "could not clear provider receipt-backed IR outbox rows"};
  }
  affectedRows +=
      static_cast<std::size_t>(std::max(0, sqlite3_changes(database)));

  SqliteStatementHandle receiptStatement;
  if (prepareSqliteStatement(
          database,
          "DELETE FROM ir_submission_receipts WHERE provider_id=?",
          receiptStatement) != SQLITE_OK ||
      sqlite3_bind_text(receiptStatement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(receiptStatement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not clear provider IR submission receipts"};
  }
  affectedRows +=
      static_cast<std::size_t>(std::max(0, sqlite3_changes(database)));

  SqliteStatementHandle remoteStatement;
  if (prepareSqliteStatement(
          database, "DELETE FROM ir_remote_scores WHERE provider_id=?",
          remoteStatement) != SQLITE_OK ||
      sqlite3_bind_text(remoteStatement.get(), 1, providerId.data(),
                        static_cast<int>(providerId.size()),
                        SQLITE_TRANSIENT) != SQLITE_OK ||
      sqlite3_step(remoteStatement.get()) != SQLITE_DONE) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic = "could not clear provider IR remote scores"};
  }
  affectedRows +=
      static_cast<std::size_t>(std::max(0, sqlite3_changes(database)));

  if (!clearMirrorState(database, providerId) || !transaction.commit(transactionError)) {
    return {.status = ir::IrOutboxMutationStatus::StorageFailure,
            .diagnostic =
                "could not commit provider IR account evidence clear"};
  }
  return {.status = affectedRows == 0 ? ir::IrOutboxMutationStatus::NotFound
                                      : ir::IrOutboxMutationStatus::Updated,
          .affectedRows = affectedRows};
}
