// Fill out your copyright notice in the Description page of Project Settings.

#include "ChartRepository.h"
#include "../archive/ArchiveSourceAccess.h"
#include "ChartRepositoryInternal.h"
#include "ChartSqlExpressions.h"
#include "ChartStorageIdentity.h"
#include "../ArchiveFile.h"
#include "../LongNoteModeUtils.h"
#include "ScoreRepository.h"
#include "ScoreCacheQueries.h"
#include "SqliteRAII.h"
#include "../Utils.h"
#include <SDL3/SDL.h>
#include "../path.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <system_error>
#include <utility>
#include "../targets.h"
#if TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#include "../downloads/DownloadPublicationPaths.h"
#endif

namespace {
constexpr int kChartDatabaseSchemaVersion = 20;

std::string columnString(sqlite3_stmt *stmt, int idx);

path_t readStoredPath(sqlite3_stmt *stmt, int idx) {
#ifdef _WIN32
  if (sqlite3_column_type(stmt, idx) == SQLITE_NULL) {
    return {};
  }
  const int size = sqlite3_column_bytes(stmt, idx);
  const auto utf8 = std::string(
      reinterpret_cast<const char *>(sqlite3_column_text(stmt, idx)), size);
  return utf8_to_path_t(utf8);
#else
  const auto *text =
      reinterpret_cast<const char *>(sqlite3_column_text(stmt, idx));
  return text != nullptr ? path_t(text) : path_t();
#endif
}

bool pathIsInsideDirectory(const std::filesystem::path &path,
                           const std::filesystem::path &directory) {
  if (path.empty() || directory.empty()) {
    return false;
  }

  const std::filesystem::path normalizedPath = path.lexically_normal();
  const std::filesystem::path normalizedDirectory =
      directory.lexically_normal();
  if (normalizedPath == normalizedDirectory) {
    return false;
  }

  const std::filesystem::path relative =
      normalizedPath.lexically_relative(normalizedDirectory);
  if (relative.empty() || relative.is_absolute()) {
    return false;
  }

  const auto first = relative.begin();
  if (first == relative.end()) {
    return false;
  }
  return *first != std::filesystem::path("..") &&
         *first != std::filesystem::path(".");
}

void logSqlErrorText(const char *context, const std::string &error) {
  std::cerr << "SQL error while " << context << ": " << error << "\n";
}

void logSqlError(const char *context, sqlite3 *db) {
  logSqlErrorText(context, sqliteDatabaseError(db));
}

void logSdlSqlErrorText(const char *context, const std::string &error) {
  SDL_Log("SQL error while %s: %s", context, error.c_str());
}

void logSdlSqlError(const char *context, sqlite3 *db) {
  logSdlSqlErrorText(context, sqliteDatabaseError(db));
}

bool execSql(sqlite3 *db, const char *query, const char *context) {
  return executeSqliteLogged(db, query, context, logSqlErrorText);
}

bool execSqlAllowDuplicateColumn(sqlite3 *db, const char *query,
                                 const char *context) {
  return executeSqliteLogged(db, query, context, logSqlErrorText,
                             "duplicate column name");
}

int databaseUserVersion(sqlite3 *db) {
  SqliteStatementHandle stmt;
  const int rc = prepareSqliteStatement(db, "PRAGMA user_version", stmt);
  if (rc != SQLITE_OK) {
    logSqlError("reading chart database version", db);
    return 0;
  }
  if (sqlite3_step(stmt.get()) != SQLITE_ROW) {
    return 0;
  }
  return sqlite3_column_int(stmt.get(), 0);
}

bool setDatabaseUserVersion(sqlite3 *db, int version) {
  const std::string query =
      "PRAGMA user_version = " + std::to_string(std::max(0, version));
  return execSql(db, query.c_str(), "updating chart database version");
}

bool sqliteTableExists(sqlite3 *db, const char *tableName, bool &exists,
                       const char *context) {
  if (const auto error = querySqliteTableExists(db, tableName, exists)) {
    logSqlErrorText(context, *error);
    return false;
  }
  return true;
}

bool createChartMetaTableSchema(sqlite3 *db) {
  const char *query =
      "CREATE TABLE IF NOT EXISTS chart_meta ("
      "path       TEXT primary key,"
      "md5        TEXT not null,"
      "sha256     TEXT not null,"
      "title      TEXT,"
      "subtitle   TEXT,"
      "genre      TEXT,"
      "artist     TEXT,"
      "sub_artist  TEXT,"
      "folder     TEXT,"
      "stage_file  TEXT,"
      "banner     TEXT,"
      "back_bmp    TEXT,"
      "preview    TEXT,"
      "level      REAL,"
      "difficulty INTEGER,"
      "total     REAL,"
      "has_total INTEGER NOT NULL DEFAULT 0,"
      "bpm       REAL,"
      "max_bpm     REAL,"
      "min_bpm     REAL,"
      "length     INTEGER,"
      "rank      INTEGER,"
      "rank_type INTEGER NOT NULL DEFAULT 0,"
      "total_is_relative INTEGER NOT NULL DEFAULT 0,"
      "bmson_mode_hint TEXT NOT NULL DEFAULT '',"
      "player    INTEGER,"
      "keys     INTEGER,"
      "total_notes INTEGER,"
      "total_long_notes INTEGER,"
      "total_scratch_notes INTEGER,"
      "total_backspin_notes INTEGER,"
      "ln_mode INTEGER NOT NULL DEFAULT 0,"
      "has_document INTEGER NOT NULL DEFAULT 0,"
      "has_bpm_stop INTEGER NOT NULL DEFAULT 0,"
      "has_scroll_change INTEGER NOT NULL DEFAULT 0,"
      "add_date INTEGER NOT NULL DEFAULT 0,"
      "total_landmine_notes INTEGER NOT NULL DEFAULT 0,"
      "has_random_sequence INTEGER NOT NULL DEFAULT 0,"
      "most_prevalent_bpm REAL NOT NULL DEFAULT 0,"
      "has_bga INTEGER NOT NULL DEFAULT 0,"
      "source_priority INTEGER,"
      "source_archive_size INTEGER,"
      "parser_generation INTEGER NOT NULL DEFAULT 0,"
      "source_file_size INTEGER NOT NULL DEFAULT -1,"
      "source_mtime_ns INTEGER NOT NULL DEFAULT 0,"
      "source_change_ns INTEGER NOT NULL DEFAULT -1,"
      "explicit_preview INTEGER NOT NULL DEFAULT 0"
      ")";
  return execSql(db, query, "creating chart meta table");
}

bool createFolderTableSchema(sqlite3 *db) {
  // These are FolderData's path, date, and adddate fields. The selector's
  // remaining FolderData fields are derived by the existing physical-folder
  // projection rather than assigned unrelated defaults here.
  const char *query =
      "CREATE TABLE IF NOT EXISTS folder ("
      "path TEXT PRIMARY KEY,"
      "date INTEGER NOT NULL DEFAULT 0,"
      "adddate INTEGER NOT NULL DEFAULT 0"
      ")";
  return execSql(db, query, "creating folder table");
}

std::optional<std::string> normalizedPathTextForStorage(
    const std::string &original) {
  if (original.empty()) {
    return std::nullopt;
  }

  std::filesystem::path path(utf8_to_path_t(original));
  if (path.empty()) {
    return std::nullopt;
  }
  chart_storage_identity::ToAbsolutePath(path);
  chart_storage_identity::ToRelativePath(path);
  path = path.lexically_normal();

  const std::string normalized = fspath_to_utf8(path);
  if (normalized == original) {
    return std::nullopt;
  }
  return normalized;
}

bool normalizedPathValueExists(sqlite3_stmt *stmt,
                               const std::string &normalized) {
  sqlite3_reset(stmt);
  sqlite3_clear_bindings(stmt);
  bindSqliteText(stmt, 1, normalized);
  const bool exists = sqlite3_step(stmt) == SQLITE_ROW;
  return exists;
}

bool normalizeStoredPathColumn(sqlite3 *db, const char *table,
                               const char *column, bool primaryKey) {
  struct PendingNormalization {
    sqlite3_int64 rowid = 0;
    std::string normalized;
  };

  std::string selectQuery = "SELECT rowid, ";
  selectQuery += column;
  selectQuery += " FROM ";
  selectQuery += table;
  selectQuery += " WHERE ";
  selectQuery += column;
  selectQuery += " IS NOT NULL AND ";
  selectQuery += column;
  selectQuery += " != ''";

  SqliteStatementHandle selectStmt;
  int rc = prepareSqliteStatement(db, selectQuery, selectStmt);
  if (rc != SQLITE_OK) {
    return false;
  }

  std::vector<PendingNormalization> pending;
  while (sqlite3_step(selectStmt.get()) == SQLITE_ROW) {
    const sqlite3_int64 rowid = sqlite3_column_int64(selectStmt.get(), 0);
    const auto *text = reinterpret_cast<const char *>(
        sqlite3_column_text(selectStmt.get(), 1));
    if (text == nullptr) {
      continue;
    }

    const auto normalized = normalizedPathTextForStorage(text);
    if (normalized.has_value()) {
      pending.push_back({.rowid = rowid, .normalized = *normalized});
    }
  }
  if (pending.empty()) {
    return false;
  }

  std::string updateQuery =
      std::string(primaryKey ? "UPDATE OR IGNORE " : "UPDATE ") + table +
      " SET " + column + " = ? WHERE rowid = ?";
  SqliteStatementHandle updateStmt;
  rc = prepareSqliteStatement(db, updateQuery, updateStmt);
  if (rc != SQLITE_OK) {
    return false;
  }

  SqliteStatementHandle existsStmt;
  SqliteStatementHandle deleteStmt;
  if (primaryKey) {
    std::string existsQuery = "SELECT 1 FROM ";
    existsQuery += table;
    existsQuery += " WHERE ";
    existsQuery += column;
    existsQuery += " = ? LIMIT 1";
    rc = prepareSqliteStatement(db, existsQuery, existsStmt);
    if (rc != SQLITE_OK) {
      return false;
    }

    std::string deleteQuery = "DELETE FROM ";
    deleteQuery += table;
    deleteQuery += " WHERE rowid = ?";
    rc = prepareSqliteStatement(db, deleteQuery, deleteStmt);
    if (rc != SQLITE_OK) {
      return false;
    }
  }

  bool changed = false;
  for (const auto &item : pending) {
    sqlite3_reset(updateStmt.get());
    sqlite3_clear_bindings(updateStmt.get());
    bindSqliteText(updateStmt.get(), 1, item.normalized);
    sqlite3_bind_int64(updateStmt.get(), 2, item.rowid);
    rc = sqlite3_step(updateStmt.get());
    if (rc == SQLITE_DONE && sqlite3_changes(db) > 0) {
      changed = true;
      continue;
    }

    if (!primaryKey ||
        !normalizedPathValueExists(existsStmt.get(), item.normalized)) {
      continue;
    }
    sqlite3_reset(deleteStmt.get());
    sqlite3_clear_bindings(deleteStmt.get());
    sqlite3_bind_int64(deleteStmt.get(), 1, item.rowid);
    if (sqlite3_step(deleteStmt.get()) == SQLITE_DONE &&
        sqlite3_changes(db) > 0) {
      changed = true;
    }
  }

  if (changed) {
    SDL_Log("Normalized stored app document paths in %s.%s", table, column);
  }
  return changed;
}

sqlite3_int64 clampSqlInteger(std::uint64_t value) {
  return value > static_cast<std::uint64_t>(
                     std::numeric_limits<sqlite3_int64>::max())
             ? std::numeric_limits<sqlite3_int64>::max()
             : static_cast<sqlite3_int64>(value);
}

bool createChartMetadataRebuildStateTable(sqlite3 *db) {
  const char *query =
      "CREATE TABLE IF NOT EXISTS chart_meta_rebuild_state ("
      "id INTEGER PRIMARY KEY CHECK(id = 1),"
      "required INTEGER NOT NULL DEFAULT 0,"
      "updated_at TEXT DEFAULT CURRENT_TIMESTAMP"
      ")";
  return execSql(db, query, "creating chart metadata rebuild state table");
}

bool setChartMetadataRebuildRequired(sqlite3 *db, bool required) {
  if (!createChartMetadataRebuildStateTable(db)) {
    return false;
  }
  const char *query =
      "INSERT INTO chart_meta_rebuild_state (id, required, updated_at) "
      "VALUES (1, ?, CURRENT_TIMESTAMP) "
      "ON CONFLICT(id) DO UPDATE SET required = excluded.required, "
      "updated_at = CURRENT_TIMESTAMP";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "preparing chart metadata rebuild state",
                                    logSqlErrorText)) {
    return false;
  }
  sqlite3_bind_int(stmt.get(), 1, required ? 1 : 0);
  if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
    logSqlError("updating chart metadata rebuild state", db);
    return false;
  }
  return true;
}

bool clearChartMetadataRebuildRequiredIfPresent(sqlite3 *db) {
  bool tableExists = false;
  if (!sqliteTableExists(db, "chart_meta_rebuild_state", tableExists,
                         "checking chart metadata rebuild state table")) {
    return false;
  }
  if (!tableExists) {
    return true;
  }
  return setChartMetadataRebuildRequired(db, false);
}

bool invalidateChartMetadataForNormalScan(sqlite3 *db, bool &completed,
                                         bool preserveAddedDates = false) {
  completed = false;
  if (!execSql(db, "SAVEPOINT chart_metadata_rebuild_migration",
               "starting chart metadata rebuild migration")) {
    return false;
  }

  bool ok = true;
  if (preserveAddedDates) {
    // Added dates cannot be recovered by parsing the source files. Keep them
    // through interrupted scans and archive-prefix replacement until the full
    // library rebuild completes.
    ok = execSql(db,
                 "CREATE TABLE IF NOT EXISTS chart_meta_rebuild_add_dates("
                 "path TEXT PRIMARY KEY,add_date INTEGER NOT NULL) WITHOUT ROWID",
                 "creating chart rebuild added dates") &&
         execSql(db,
                 "INSERT OR IGNORE INTO chart_meta_rebuild_add_dates "
                 "SELECT path,add_date FROM chart_meta",
                 "preserving chart rebuild added dates");
  }
  const char *queries[] = {
      "DROP TABLE IF EXISTS chart_meta",
      "DROP TABLE IF EXISTS solid_archives",
      "DROP TABLE IF EXISTS archive_scan_cache",
      "DROP TABLE IF EXISTS chart_scan_checkpoint",
      "DROP TABLE IF EXISTS chart_scan_completed_archive",
  };
  for (const auto *query : queries) {
    if (!ok || !execSql(db, query, "invalidating chart metadata cache")) {
      ok = false;
      break;
    }
  }
  if (ok && !preserveAddedDates) {
    ok = execSql(db, "DROP TABLE IF EXISTS folder",
                 "invalidating chart folder cache");
  }
  if (ok) {
    ok = createChartMetaTableSchema(db);
  }
  if (ok && preserveAddedDates) {
    ok = execSql(db,
                 "CREATE TRIGGER restore_chart_meta_rebuild_add_date "
                 "AFTER INSERT ON chart_meta WHEN EXISTS(SELECT 1 FROM "
                 "chart_meta_rebuild_add_dates WHERE path=NEW.path) BEGIN "
                 "UPDATE chart_meta SET add_date=(SELECT add_date FROM "
                 "chart_meta_rebuild_add_dates WHERE path=NEW.path) "
                 "WHERE path=NEW.path; END",
                 "restoring chart added dates during rebuild");
  }
  if (ok) {
    ok = createFolderTableSchema(db);
  }
  if (ok) {
    ok = setChartMetadataRebuildRequired(db, true);
  }

  if (ok) {
    if (!execSql(db, "RELEASE chart_metadata_rebuild_migration",
                 "committing chart metadata rebuild migration")) {
      execSql(db, "ROLLBACK TO chart_metadata_rebuild_migration",
              "rolling back chart metadata rebuild migration after commit "
              "failure");
      execSql(db, "RELEASE chart_metadata_rebuild_migration",
              "releasing chart metadata rebuild migration after commit "
              "failure");
      return false;
    }
  } else {
    execSql(db, "ROLLBACK TO chart_metadata_rebuild_migration",
            "rolling back chart metadata rebuild migration");
    execSql(db, "RELEASE chart_metadata_rebuild_migration",
            "releasing chart metadata rebuild migration");
    return false;
  }

  SDL_Log("Chart metadata cache invalidated; normal library scan will rebuild");
  chart_repository_detail::BumpLibraryRevision();
  completed = true;
  return true;
}

class ChartDatabaseMigrationPass {
public:
  using RunFunction = bool (*)(sqlite3 *, bool &completed);

  constexpr ChartDatabaseMigrationPass(int targetVersion, const char *name,
                                       RunFunction run)
      : targetVersion_(targetVersion), name_(name), run_(run) {}

  int targetVersion() const { return targetVersion_; }
  const char *name() const { return name_; }

  bool run(sqlite3 *db, bool &completed) const { return run_(db, completed); }

private:
  int targetVersion_;
  const char *name_;
  RunFunction run_;
};

bool migrateChartDatabaseToVersion1(sqlite3 *db, bool &completed) {
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool normalizeExistingChartTablePaths(sqlite3 *db, const char *table,
                                      const char *column, bool primaryKey,
                                      bool &changed) {
  bool exists = false;
  if (!sqliteTableExists(db, table, exists,
                         "checking chart path normalization table")) {
    return false;
  }
  if (!exists) {
    return true;
  }
  changed = normalizeStoredPathColumn(db, table, column, primaryKey) || changed;
  return true;
}

bool normalizeExistingChartTableHashes(sqlite3 *db, const char *table,
                                       const char *md5Column,
                                       const char *sha256Column,
                                       bool &changed) {
  bool exists = false;
  if (!sqliteTableExists(db, table, exists,
                         "checking chart hash normalization table")) {
    return false;
  }
  if (!exists) {
    return true;
  }
  // Check both hashes in one table scan and leave canonical rows untouched.
  const auto md5 = asobmshow::chart_sql::normalizedSqlHash(md5Column);
  const auto sha256 = asobmshow::chart_sql::normalizedSqlHash(sha256Column);
  const std::string query = std::string("UPDATE ") + table + " SET " +
      md5Column + " = " + md5 + ", " + sha256Column + " = " + sha256 +
      " WHERE " + md5Column + " != " + md5 + " OR " + sha256Column + " != " + sha256;
  if (!execSql(db, query.c_str(), "normalizing stored chart hashes")) return false;
  if (sqlite3_changes(db) > 0) changed = true;
  return true;
}

bool migrateChartDatabaseToVersion2(sqlite3 *db, bool &completed) {
  bool changed = false;
  if (!normalizeExistingChartTablePaths(db, "chart_meta", "path", true,
                                        changed) ||
      !normalizeExistingChartTablePaths(db, "chart_meta", "folder", false,
                                        changed) ||
      !normalizeExistingChartTablePaths(db, "chart_favorites", "chart_path",
                                        true, changed) ||
      !normalizeExistingChartTablePaths(db, "solid_archives", "path", true,
                                        changed) ||
      !normalizeExistingChartTablePaths(db, "entries", "path", true,
                                        changed) ||
      !normalizeExistingChartTablePaths(db, "chart_scan_checkpoint",
                                        "last_path", false, changed) ||
      !normalizeExistingChartTablePaths(db, "chart_scan_checkpoint",
                                        "archive_path", false, changed) ||
      !normalizeExistingChartTablePaths(db, "archive_scan_cache", "path",
                                        true, changed) ||
      !normalizeExistingChartTableHashes(db, "chart_meta", "md5", "sha256",
                                         changed) ||
      !normalizeExistingChartTableHashes(db, "chart_favorites", "chart_md5",
                                         "chart_sha256", changed) ||
      !normalizeExistingChartTableHashes(db, "difficulty_table_entries", "md5",
                                         "sha256", changed) ||
      !normalizeExistingChartTableHashes(db, "difficulty_course_entries",
                                         "md5", "sha256", changed)) {
    return false;
  }
  if (changed) {
    chart_repository_detail::BumpLibraryRevision();
  }
  completed = true;
  return true;
}

bool migrateChartDatabaseToVersion3(sqlite3 *db, bool &completed) {
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool migrateChartDatabaseToVersion4(sqlite3 *db, bool &completed) {
  // Beatoraja derives CONTENT_TEXT while it walks each chart directory. The
  // older cache has no equivalent source fact, so a normal rescan is required
  // instead of fabricating a value for already-indexed charts.
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool createSongReviewTable(sqlite3 *db) {
  // Pinned SongReviewAccessor stores this exact record shape.  Its separate
  // database is an application layout detail; the chart repository owns the
  // same durable per-SHA authority here.
  return execSql(db,
                 "CREATE TABLE IF NOT EXISTS review ("
                 "sha256 TEXT NOT NULL,"
                 "tag TEXT,"
                 "favorite INTEGER,"
                 "levelreview REAL,"
                 "comment TEXT,"
                 "PRIMARY KEY(sha256)"
                 ")",
                 "creating song review table");
}

bool migrateChartDatabaseToVersion5(sqlite3 *db, bool &completed) {
  if (!createSongReviewTable(db)) {
    return false;
  }

  bool favoritesExist = false;
  if (!sqliteTableExists(db, "chart_favorites", favoritesExist,
                         "checking legacy chart favorites")) {
    return false;
  }
  if (favoritesExist &&
      !execSql(db,
               "INSERT INTO review(sha256, favorite) "
               "SELECT chart_sha256, 2 FROM chart_favorites "
               "WHERE chart_sha256 != '' "
               "ON CONFLICT(sha256) DO UPDATE SET "
               "favorite = review.favorite | excluded.favorite",
               "migrating legacy chart favorites to song reviews")) {
    return false;
  }
  completed = true;
  return true;
}

bool migrateChartDatabaseToVersion6(sqlite3 *db, bool &completed) {
  if (!ensureSqliteTableColumnLogged(
          db, "chart_meta", "has_bpm_stop",
          "ALTER TABLE chart_meta "
          "ADD COLUMN has_bpm_stop INTEGER NOT NULL DEFAULT 0",
          "checking chart BPM-stop column", "adding chart BPM-stop column",
          logSqlErrorText) ||
      !ensureSqliteTableColumnLogged(
          db, "chart_meta", "has_scroll_change",
          "ALTER TABLE chart_meta "
          "ADD COLUMN has_scroll_change INTEGER NOT NULL DEFAULT 0",
          "checking chart scroll-change column",
          "adding chart scroll-change column", logSqlErrorText)) {
    return false;
  }
  // SongData derives both feature bits from the full timeline model. Older
  // chart_meta rows contain no equivalent source fact, so they must be
  // rebuilt by the normal scanner rather than assigned a guessed value.
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool migrateChartDatabaseToVersion7(sqlite3 *db, bool &completed) {
  if (!ensureSqliteTableColumnLogged(
          db, "chart_meta", "add_date",
          "ALTER TABLE chart_meta "
          "ADD COLUMN add_date INTEGER NOT NULL DEFAULT 0",
          "checking chart add date column", "adding chart add date column",
          logSqlErrorText)) {
    return false;
  }
  // Existing Aso rows have no SongData.adddate source fact. Re-discover them
  // through the normal scanner, which is also how Beatoraja assigns adddate.
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool migrateChartDatabaseToVersion8(sqlite3 *db, bool &completed) {
  if (!ensureSqliteTableColumnLogged(
          db, "chart_meta", "total_landmine_notes",
          "ALTER TABLE chart_meta "
          "ADD COLUMN total_landmine_notes INTEGER NOT NULL DEFAULT 0",
          "checking chart landmine column", "adding chart landmine column",
          logSqlErrorText) ||
      !ensureSqliteTableColumnLogged(
          db, "chart_meta", "has_random_sequence",
          "ALTER TABLE chart_meta "
          "ADD COLUMN has_random_sequence INTEGER NOT NULL DEFAULT 0",
          "checking chart random-sequence column",
          "adding chart random-sequence column", logSqlErrorText) ||
      !ensureSqliteTableColumnLogged(
          db, "chart_meta", "most_prevalent_bpm",
          "ALTER TABLE chart_meta "
          "ADD COLUMN most_prevalent_bpm REAL NOT NULL DEFAULT 0",
          "checking chart main BPM column", "adding chart main BPM column",
          logSqlErrorText)) {
    return false;
  }
  // Older rows do not contain SongData's mine/random feature facts or the
  // separately calculated SongInformation.mainbpm value.
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool migrateChartDatabaseToVersion9(sqlite3 *db, bool &completed) {
  if (!ensureSqliteTableColumnLogged(
          db, "chart_meta", "has_bga",
          "ALTER TABLE chart_meta "
          "ADD COLUMN has_bga INTEGER NOT NULL DEFAULT 0",
          "checking chart BGA-content column", "adding chart BGA-content column",
          logSqlErrorText)) {
    return false;
  }
  // Older rows have no BMSModel#getBgaList-equivalent fact. Rebuild rather
  // than deriving it from #BMP declarations or display metadata.
  return invalidateChartMetadataForNormalScan(db, completed);
}

bool migrateChartDatabaseToVersion10(sqlite3 *db, bool &completed) {
  // FolderData.date/adddate cannot be recovered from chart records. Keep
  // existing chart metadata and let the next source-equivalent library walk
  // establish the folder records from the file system.
  if (!createFolderTableSchema(db)) {
    return false;
  }
  completed = true;
  return true;
}

bool migrateChartDatabaseToVersion11(sqlite3 *db, bool &completed) {
  for (const auto *table : {"archive_scan_cache", "chart_scan_completed_archive"}) {
    bool exists = false;
    if (!sqliteTableExists(db, table, exists,
                           "checking legacy solid archive classification cache")) {
      return false;
    }
    if (!exists) {
      continue;
    }
    const bool scanCache = std::string_view(table) == "archive_scan_cache";
    const std::string column = scanCache ? "path" : "archive_path";
    const std::string query = std::string("DELETE FROM ") + table +
        " WHERE (lower(" + column + ") LIKE '%.7z' OR lower(" + column +
        ") LIKE '%.cb7')" + (scanCache ? " AND solid = 0" : "");
    if (!execSql(db, query.c_str(), "invalidating legacy solid archive classification")) {
      return false;
    }
  }
  completed = true;
  return true;
}

bool runChartDatabaseMigrationPasses(
    sqlite3 *db, const ChartDatabaseMigrationPass *passes,
    std::size_t passCount, int latestVersion) {
  int currentVersion = databaseUserVersion(db);
  if (currentVersion >= latestVersion) {
    return true;
  }

  for (std::size_t i = 0; i < passCount; ++i) {
    const ChartDatabaseMigrationPass &pass = passes[i];
    if (currentVersion >= pass.targetVersion()) {
      continue;
    }

    bool completed = false;
    if (!pass.run(db, completed)) {
      std::cerr << "Chart database migration failed for version "
                << pass.targetVersion() << " (" << pass.name() << ")\n";
      return false;
    }
    if (!completed) {
      return true;
    }
    if (!setDatabaseUserVersion(db, pass.targetVersion())) {
      return false;
    }
    currentVersion = pass.targetVersion();
  }

  if (currentVersion < latestVersion) {
    std::cerr << "No chart database migration pass reached version "
              << latestVersion << "\n";
    return false;
  }
  return true;
}

bool migrateChartDatabaseToVersion12(sqlite3 *db, bool &completed) {
  bool hasRankType = false;
  if (const auto error =
          querySqliteTableHasColumn(db, "chart_meta", "rank_type", hasRankType)) {
    logSqlErrorText("checking chart judge rank source", *error);
    return false;
  }
  if (hasRankType) {
    completed = true;
    return true;
  }
  // Old metadata cannot distinguish authored RANK from DEFEXRANK, and used
  // EASY for a missing RANK. Reparse source charts rather than guessing.
  return invalidateChartMetadataForNormalScan(db, completed, true);
}

bool migrateChartDatabaseSchema(sqlite3 *db) {
  static constexpr ChartDatabaseMigrationPass kMigrationPasses[] = {
      {1, "chart metadata rebuild", migrateChartDatabaseToVersion1},
      {2, "normalize chart identity storage", migrateChartDatabaseToVersion2},
      {3, "persist authored TOTAL metadata", migrateChartDatabaseToVersion3},
      {4, "persist folder document metadata", migrateChartDatabaseToVersion4},
      {5, "persist SongReview favorite flags", migrateChartDatabaseToVersion5},
      {6, "persist stop and scroll sequence flags",
       migrateChartDatabaseToVersion6},
      {7, "persist chart library add dates", migrateChartDatabaseToVersion7},
      {8, "persist selector chart feature metadata",
       migrateChartDatabaseToVersion8},
      {9, "persist chart BGA content metadata",
       migrateChartDatabaseToVersion9},
      {10, "persist selector folder add dates", migrateChartDatabaseToVersion10},
      {11, "refresh 7-Zip solid classification", migrateChartDatabaseToVersion11},
      {12, "preserve chart judge rank source", migrateChartDatabaseToVersion12},
      {13, "refresh parser semantic metadata", [](sqlite3 *db, bool &completed) {
         // Ordinary files and unchanged archives otherwise keep counts, key
         // modes and timing produced by an older parser indefinitely.
         return invalidateChartMetadataForNormalScan(db, completed, true);
       }},
      {14, "refresh malformed long-note counts", [](sqlite3 *db, bool &completed) {
         return invalidateChartMetadataForNormalScan(db, completed, true);
       }},
      {15, "persist bmson gauge units", [](sqlite3 *db, bool &completed) {
         bool hasColumn = false;
         if (const auto error = querySqliteTableHasColumn(
                 db, "chart_meta", "total_is_relative", hasColumn)) {
           logSqlErrorText("checking chart gauge units", *error);
           return false;
         }
         completed = hasColumn || execSql(db,
             "ALTER TABLE chart_meta ADD COLUMN total_is_relative INTEGER NOT NULL DEFAULT 0",
             "adding chart gauge units");
         return completed;
       }},
      {16, "persist bmson layout hint", [](sqlite3 *db, bool &completed) {
         bool hasColumn = false;
         if (const auto error = querySqliteTableHasColumn(
                 db, "chart_meta", "bmson_mode_hint", hasColumn)) {
           logSqlErrorText("checking chart layout hint", *error);
           return false;
         }
         completed = hasColumn || execSql(db,
             "ALTER TABLE chart_meta ADD COLUMN bmson_mode_hint TEXT NOT NULL DEFAULT ''",
             "adding chart layout hint");
         return completed;
       }},
      {17, "normalize difficulty entry hashes", [](sqlite3 *db, bool &completed) {
         // Older table replacements could store mixed-case hashes after the
         // version 2 migration. Indexed label lookups compare stored bytes.
         std::string error;
         SqliteTransactionHandle transaction(db, "BEGIN", error);
         bool changed = false;
         if (!transaction.active() ||
             !normalizeExistingChartTableHashes(db, "difficulty_table_entries",
                                                "md5", "sha256", changed) ||
             !normalizeExistingChartTableHashes(db, "difficulty_course_entries",
                                                "md5", "sha256", changed) ||
             !transaction.commit(error)) {
           return false;
         }
         if (changed) chart_repository_detail::BumpLibraryRevision();
         completed = true;
         return true;
       }},
      {18, "stabilize iOS Documents keys", [](sqlite3 *db, bool &completed) {
         completed = !(TARGET_OS_IOS || TARGET_OS_SIMULATOR) ||
                     chart_repository_detail::MigrateIOSDocumentsPaths(db);
         return completed;
       }},
      {19, "track chart parser and source evidence", [](sqlite3 *db, bool &completed) {
         // Keep historical metadata available until the actual file can be
         // read. A generation of zero never authorizes a cache hit.
         std::string error;
         SqliteTransactionHandle transaction(db, "BEGIN", error);
         if (!transaction.active()) return false;
         for (const auto &[column, initial] :
              {std::pair{"parser_generation", 0}, {"source_file_size", -1},
               {"source_mtime_ns", 0}, {"explicit_preview", 0}}) {
           bool exists = false;
           if (querySqliteTableHasColumn(db, "chart_meta", column, exists)) return false;
           const std::string sql = "ALTER TABLE chart_meta ADD COLUMN " +
               std::string(column) + " INTEGER NOT NULL DEFAULT " + std::to_string(initial);
           if (!exists && !execSql(db, sql.c_str(), "adding chart scan evidence")) return false;
         }
         completed = transaction.commit(error);
         return completed;
       }},
      {20, "track loose chart change timestamps", [](sqlite3 *db, bool &completed) {
         completed = ensureSqliteTableColumnLogged(
             db, "chart_meta", "source_change_ns",
             "ALTER TABLE chart_meta ADD COLUMN source_change_ns INTEGER NOT NULL DEFAULT -1",
             "checking chart source change timestamp", "adding chart source change timestamp",
             logSqlErrorText);
         return completed;
       }},
  };
  return runChartDatabaseMigrationPasses(
      db, kMigrationPasses,
      sizeof(kMigrationPasses) / sizeof(kMigrationPasses[0]),
      kChartDatabaseSchemaVersion);
}

bool createChartScanCheckpointTable(sqlite3 *db) {
  if (!execSql(db, "CREATE TABLE IF NOT EXISTS chart_scan_pending(path TEXT PRIMARY KEY)",
               "creating pending scan roots")) return false;
  const char *query =
      "CREATE TABLE IF NOT EXISTS chart_scan_checkpoint ("
      "id INTEGER PRIMARY KEY CHECK(id = 1),"
      "scan_signature TEXT NOT NULL DEFAULT '',"
      "phase TEXT NOT NULL DEFAULT '',"
      "next_index INTEGER NOT NULL DEFAULT 0,"
      "sub_index INTEGER NOT NULL DEFAULT 0,"
      "last_path TEXT NOT NULL DEFAULT '',"
      "archive_path TEXT NOT NULL DEFAULT '',"
      "archive_size INTEGER NOT NULL DEFAULT 0,"
      "archive_mtime_ns INTEGER NOT NULL DEFAULT 0,"
      "last_inner_path TEXT NOT NULL DEFAULT '',"
      "updated_at TEXT DEFAULT CURRENT_TIMESTAMP"
      ")";
  if (!execSql(db, query, "creating chart scan checkpoint table")) {
    return false;
  }
  const char *completedQuery =
      "CREATE TABLE IF NOT EXISTS chart_scan_completed_archive ("
      "archive_path TEXT NOT NULL,"
      "archive_size INTEGER NOT NULL DEFAULT 0,"
      "mtime_ns INTEGER NOT NULL DEFAULT 0,"
      "PRIMARY KEY (archive_path, archive_size, mtime_ns)"
      ")";
  if (!execSql(db, completedQuery, "creating completed archive table")) {
    return false;
  }
  return true;
}

bool clearChartScanCheckpoint(sqlite3 *db) {
  if (!createChartScanCheckpointTable(db)) {
    return false;
  }
  if (!execSql(db, "DELETE FROM chart_scan_checkpoint",
               "clearing chart scan checkpoint")) {
    return false;
  }
  return execSql(db, "DELETE FROM chart_scan_completed_archive",
                 "clearing completed archive records");
}

bool createArchiveScanCacheTable(sqlite3 *db) {
  const char *query =
      "CREATE TABLE IF NOT EXISTS archive_scan_cache ("
      "path TEXT PRIMARY KEY,"
      "archive_size INTEGER NOT NULL DEFAULT 0,"
      "mtime_ns INTEGER NOT NULL DEFAULT 0,"
      "solid INTEGER NOT NULL DEFAULT 0,"
      "uncompressed_size INTEGER NOT NULL DEFAULT 0,"
      "file_count INTEGER NOT NULL DEFAULT 0,"
      "chart_count INTEGER NOT NULL DEFAULT -1,"
      "recognition_version INTEGER NOT NULL DEFAULT 0,"
      "updated_at TEXT DEFAULT CURRENT_TIMESTAMP"
      ")";
  if (!execSql(db, query, "creating archive scan cache table")) {
    return false;
  }
  if (!execSqlAllowDuplicateColumn(
          db,
          "ALTER TABLE archive_scan_cache "
          "ADD COLUMN chart_count INTEGER NOT NULL DEFAULT -1",
          "migrating archive scan cache chart count")) {
    return false;
  }
  // Older caches remain valid for their existing charts. The scanner uses
  // version 0 to discover newly supported formats once, without a rebuild.
  if (!ensureSqliteTableColumnLogged(
          db, "archive_scan_cache", "recognition_version",
          "ALTER TABLE archive_scan_cache "
          "ADD COLUMN recognition_version INTEGER NOT NULL DEFAULT 0",
          "checking archive chart recognition version",
          "adding archive chart recognition version", logSqlErrorText)) {
    return false;
  }

  const char *indexes[] = {
      "CREATE INDEX IF NOT EXISTS idx_archive_scan_cache_state "
      "ON archive_scan_cache(path, archive_size, mtime_ns)",
      "CREATE INDEX IF NOT EXISTS idx_archive_scan_cache_solid "
      "ON archive_scan_cache(solid)",
  };
  for (const auto *indexQuery : indexes) {
    if (!execSql(db, indexQuery, "creating archive scan cache index")) {
      return false;
    }
  }
  return true;
}

bool deleteArchiveScanCache(sqlite3 *db,
                            const std::filesystem::path &archivePath) {
  const std::string pathText =
      chart_storage_identity::StoredPathText(archivePath);
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, "DELETE FROM archive_scan_cache WHERE path = ?", stmt,
          "preparing archive scan cache delete", logSqlErrorText)) {
    return false;
  }
  bindSqliteText(stmt.get(), 1, pathText);
  int rc = sqlite3_step(stmt.get());
  if (rc != SQLITE_DONE) {
    logSqlError("deleting archive scan cache", db);
    return false;
  }
  const bool changed = sqlite3_changes(db) > 0;
  return changed;
}

bool deleteSolidArchive(sqlite3 *db, const std::filesystem::path &archivePath) {
  const std::string pathText =
      chart_storage_identity::StoredPathText(archivePath);
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, "DELETE FROM solid_archives WHERE path = ?", stmt,
          "preparing solid archive delete", logSqlErrorText)) {
    return false;
  }
  bindSqliteText(stmt.get(), 1, pathText);
  int rc = sqlite3_step(stmt.get());
  if (rc != SQLITE_DONE) {
    logSqlError("deleting solid archive", db);
    return false;
  }
  const bool changed = sqlite3_changes(db) > 0;
  return changed;
}

bool deleteChartMetaInArchive(sqlite3 *db,
                              const std::filesystem::path &archivePath) {
  std::vector<std::filesystem::path> chartPaths;
  SqliteStatementHandle selectStmt;
  if (!prepareSqliteStatementLogged(db, "SELECT path FROM chart_meta",
                                    selectStmt,
                                    "selecting archive chart paths",
                                    logSqlErrorText)) {
    return false;
  }
  while (sqlite3_step(selectStmt.get()) == SQLITE_ROW) {
    std::filesystem::path path(utf8_to_path_t(
        sqliteColumnString(selectStmt.get(), 0)));
    chart_storage_identity::ToAbsolutePath(path);
    chartPaths.push_back(std::move(path));
  }

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, "DELETE FROM chart_meta WHERE path = ?", stmt,
          "preparing archive chart delete", logSqlErrorText)) {
    return false;
  }

  bool changed = false;
  const std::filesystem::path targetArchive = archivePath.lexically_normal();
  for (const auto &path : chartPaths) {
    if (!pathIsInsideDirectory(path, targetArchive)) {
      continue;
    }

    const std::string pathText = chart_storage_identity::StoredPathText(path);
    sqlite3_reset(stmt.get());
    sqlite3_clear_bindings(stmt.get());
    bindSqliteText(stmt.get(), 1, pathText);
    const int rc = sqlite3_step(stmt.get());
    if (rc != SQLITE_DONE) {
      logSqlError("deleting archive chart", db);
      return changed;
    }
    changed = sqlite3_changes(db) > 0 || changed;
  }
  return changed;
}

int columnInt(sqlite3_stmt *stmt, int idx) {
  return sqlite3_column_type(stmt, idx) == SQLITE_NULL
             ? 0
             : sqlite3_column_int(stmt, idx);
}

std::string columnString(sqlite3_stmt *stmt, int idx) {
  return sqliteColumnString(stmt, idx);
}

} // namespace

static bool deleteChartMeta(sqlite3 *database, std::filesystem::path path);
static int
deleteChartMetaInDirectory(sqlite3 *database,
                           const std::filesystem::path &directory,
                           const std::vector<ChartEntry> &retained, bool &changed);
static bool
deleteArchiveRecords(sqlite3 *database,
                     const std::filesystem::path &archivePath);
static bool clearChartMeta(sqlite3 *database);
static bool insertEntry(sqlite3 *database, const std::filesystem::path &path,
                        const std::string &iosBookmark);
static std::optional<std::string> storedEntryPathForResolvedPath(
    sqlite3 *database, const std::filesystem::path &path,
    bool requirePrimaryStorageEligibility);
static std::vector<ChartEntry> selectAllEntries(sqlite3 *database);
static std::vector<ChartEntry> selectEffectiveEntries(sqlite3 *database);
static bool setPrimaryStorageEntry(sqlite3 *database,
                                    const std::filesystem::path &path);
static std::optional<ChartEntry>
selectPrimaryStorageEntry(sqlite3 *database);
static bool normalizePrimaryStorageEntry(sqlite3 *database,
                                          std::vector<ChartEntry> *entries);
static bool deleteEntry(sqlite3 *database, const std::filesystem::path &path,
                        bool &changed);
static bool clearEntries(sqlite3 *database);

ChartRepository::Impl::Impl(std::filesystem::path path)
    : databasePath(std::move(path)) {}

ChartSessionStorage::ChartSessionStorage(SqliteConnectionHandle database)
    : connection(std::move(database)) {}

sqlite3 *ChartSessionStorage::database() const { return connection.get(); }

ChartRepository::Session::Impl::Impl(SqliteConnectionHandle database,
                                     ScoreRepository *scoresValue)
    : storage(std::make_shared<ChartSessionStorage>(std::move(database))),
      scores(scoresValue) {}

ScoreRepository &ChartRepository::Session::Impl::scoreRepository() {
  return scores != nullptr ? *scores : fallbackScores;
}

sqlite3 *ChartRepository::Session::Impl::database() const {
  return storage->database();
}

ChartRepository::Session::Session(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

ChartRepository::Session::~Session() = default;
ChartRepository::Session::Session(Session &&) noexcept = default;
ChartRepository::Session &
ChartRepository::Session::operator=(Session &&) noexcept = default;

bool ChartRepository::Session::EnsureSchema() {
  sqlite3 *db = impl_->database();
  return chart_repository_detail::EnsureCoreSchema(db) &&
         chart_repository_detail::EnsureDifficultySchema(db);
}

bool ChartRepository::Session::DeleteChartMeta(std::filesystem::path path) {
  return deleteChartMeta(impl_->database(), std::move(path));
}

int ChartRepository::Session::DeleteChartMetaInDirectory(
    const std::filesystem::path &directory) {
  auto *db = impl_->database();
  std::string error;
  SqliteTransactionHandle transaction(db, "BEGIN", error);
  if (!transaction.active()) return -1;
  bool changed = false;
  int count = deleteChartMetaInDirectory(db, directory, {}, changed);
  if (count < 0 || (changed && !clearChartScanCheckpoint(db)) ||
      !transaction.commit(error)) {
    return -1;
  }
  if (changed) chart_repository_detail::BumpLibraryRevision();
  return count;
}

bool ChartRepository::Session::DeleteArchiveRecords(
    const std::filesystem::path &archivePath) {
  return deleteArchiveRecords(impl_->database(), archivePath);
}

bool ChartRepository::Session::SaveUnzipRecovery(
    const ArchiveUnzipRecoveryRecord &record) {
  if (record.archivePath.empty() || record.outputFolder.empty() ||
      record.archiveKey.empty()) return false;
  auto *database = impl_->database();
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database,
          "INSERT INTO archive_unzip_recovery(output_folder, archive_path, archive_key, delete_original) "
          "VALUES(?1, ?2, ?3, ?4) ON CONFLICT(output_folder) DO UPDATE SET "
          "archive_path=excluded.archive_path, archive_key=excluded.archive_key, "
          "delete_original=excluded.delete_original", statement) != SQLITE_OK) {
    return false;
  }
  bindSqliteText(statement, 1, chart_storage_identity::StoredPathText(record.outputFolder));
  bindSqliteText(statement, 2, chart_storage_identity::StoredPathText(record.archivePath));
  bindSqliteText(statement, 3, record.archiveKey);
  sqlite3_bind_int(statement, 4, record.deleteOriginal);
  return sqlite3_step(statement) == SQLITE_DONE;
}

std::optional<std::vector<ArchiveUnzipRecoveryRecord>>
ChartRepository::Session::LoadUnzipRecovery() {
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(impl_->database(),
          "SELECT archive_path, output_folder, archive_key, delete_original "
          "FROM archive_unzip_recovery ORDER BY output_folder", statement) != SQLITE_OK) {
    return std::nullopt;
  }
  std::vector<ArchiveUnzipRecoveryRecord> records;
  int result;
  while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
    records.push_back({.archivePath = readStoredPath(statement, 0),
                       .outputFolder = readStoredPath(statement, 1),
                       .archiveKey = columnString(statement, 2),
                       .deleteOriginal = sqlite3_column_int(statement, 3) != 0});
    chart_storage_identity::ToAbsolutePath(records.back().archivePath);
    chart_storage_identity::ToAbsolutePath(records.back().outputFolder);
  }
  if (result != SQLITE_DONE) return std::nullopt;
  return records;
}

bool ChartRepository::Session::ClearUnzipRecovery(
    std::span<const std::filesystem::path> folders) {
  if (folders.empty()) return true;
  auto *database = impl_->database();
  std::string error;
  SqliteTransactionHandle transaction(database, "BEGIN IMMEDIATE", error);
  SqliteStatementHandle statement;
  if (!transaction.active() || prepareSqliteStatement(database,
          "DELETE FROM archive_unzip_recovery WHERE output_folder=?1",
          statement) != SQLITE_OK) return false;
  for (const auto &folder : folders) {
    sqlite3_reset(statement);
    bindSqliteText(statement, 1, chart_storage_identity::StoredPathText(folder));
    if (sqlite3_step(statement) != SQLITE_DONE) return false;
  }
  return transaction.commit(error);
}

bool ChartRepository::Session::ClearChartMeta() {
  return clearChartMeta(impl_->database());
}

bool ChartRepository::Session::InsertEntry(
    const std::filesystem::path &path, const std::string &iosBookmark) {
  std::string transactionError;
  SqliteTransactionHandle transaction(impl_->database(), "BEGIN",
                                      transactionError);
  if (!transaction.active() ||
      !insertEntry(impl_->database(), path, iosBookmark) ||
      !normalizePrimaryStorageEntry(impl_->database(), nullptr)) {
    return false;
  }
  return transaction.commit(transactionError);
}

std::vector<ChartEntry> ChartRepository::Session::SelectAllEntries() {
  return selectAllEntries(impl_->database());
}

bool ChartRepository::Session::FolderBookmarkUnused(const std::string &bookmark) {
  if (bookmark.empty()) return false;
  // An empty entry list can also represent a failed read. Grant release needs
  // positive confirmation that the query completed with no remaining users.
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "SELECT 1 FROM entries WHERE ios_bookmark = ?1 "
                             "OR ios_bookmark = 'android-archive-uri:' || ?1 LIMIT 1",
          statement, "checking folder bookmark references", logSqlErrorText))
    return false;
  return sqlite3_bind_text64(statement.get(), 1, bookmark.data(), bookmark.size(),
                             SQLITE_TRANSIENT, SQLITE_UTF8) == SQLITE_OK &&
         sqlite3_step(statement.get()) == SQLITE_DONE;
}

std::vector<ChartEntry> ChartRepository::Session::SelectEffectiveEntries() {
  return selectEffectiveEntries(impl_->database());
}

bool ChartRepository::Session::SetPrimaryStorageEntry(
    const std::filesystem::path &path) {
  return setPrimaryStorageEntry(impl_->database(), path);
}

std::optional<ChartEntry>
ChartRepository::Session::SelectPrimaryStorageEntry() {
  return selectPrimaryStorageEntry(impl_->database());
}

bool ChartRepository::Session::DeleteEntry(
    const std::filesystem::path &path) {
  auto *db = impl_->database();
  std::string error;
  bool changed = false;
  SqliteTransactionHandle transaction(db, "BEGIN", error);
  if (!transaction.active() || !deleteEntry(db, path, changed) ||
      !normalizePrimaryStorageEntry(db, nullptr) ||
      (changed && !clearChartScanCheckpoint(db)) || !transaction.commit(error)) {
    return false;
  }
  if (changed) chart_repository_detail::BumpLibraryRevision();
  return true;
}

bool ChartRepository::Session::DeleteEntryAndChartMetaInDirectory(
    const std::filesystem::path &path, int &removedChartCount) {
  removedChartCount = -1;
  auto *db = impl_->database();
  std::string error;
  bool changed = false;
  SqliteTransactionHandle transaction(db, "BEGIN", error);
  std::vector<ChartEntry> retained;
  if (!transaction.active() || !deleteEntry(db, path, changed) ||
      !normalizePrimaryStorageEntry(db, &retained)) {
    return false;
  }
#if TARGET_OS_ANDROID
  retained.push_back({.path = fspath_to_path_t(DefaultBmsFolderPath())});
#endif
  const int count = deleteChartMetaInDirectory(db, path, retained, changed);
  if (count < 0 || (changed && !clearChartScanCheckpoint(db)) ||
      !transaction.commit(error)) {
    return false;
  }
  removedChartCount = count;
  if (changed) chart_repository_detail::BumpLibraryRevision();
  return true;
}

bool ChartRepository::Session::ClearEntries() {
  return clearEntries(impl_->database());
}

bool ChartRepository::EnsureReady() {
  std::lock_guard lock(impl_->readinessMutex);
  if (impl_->ready) {
    return true;
  }

  const std::filesystem::path directory = impl_->databasePath.parent_path();
  std::cout << "DB Directory: " << fspath_to_utf8(directory) << "\n";
  std::error_code directoryError;
  if (!directory.empty() &&
      !Utils::EnsureDirectoryExists(directory, directoryError)) {
    std::cerr << "Can't create chart database directory "
              << fspath_to_utf8(directory) << ": "
              << directoryError.message() << "\n";
    return false;
  }
  std::cout << "DB Path: " << fspath_to_utf8(impl_->databasePath) << "\n";

  std::string openError;
  SqliteConnectionHandle connection(openValidatedSqliteDatabase(
      impl_->databasePath, kChartDatabaseSchemaVersion,
      SqliteValidatedOpenPolicy{
          .enableForeignKeys = false,
          .disableCheckpointOnClose = false,
      },
      openError));
  if (!connection) {
    std::cerr << "Can't open chart database: " << openError << "\n";
    return false;
  }
  if (const auto pragmaError =
          applySqlitePragmas(connection.get(), {"PRAGMA synchronous=NORMAL"})) {
    std::cerr << "Could not configure chart database: " << *pragmaError
              << "\n";
    return false;
  }

  const bool ok = chart_repository_detail::EnsureCoreSchema(connection.get()) &&
                  chart_repository_detail::EnsureDifficultySchema(
                      connection.get());
  impl_->ready = ok;
  return ok;
}

std::optional<ChartRepository::Session>
ChartRepository::OpenSession(ScoreRepository *scores) {
  if (!EnsureReady()) {
    return std::nullopt;
  }

  sqlite3 *raw = nullptr;
  const std::string pathText = fspath_to_utf8(impl_->databasePath);
  const int openRc = sqlite3_open_v2(
      pathText.c_str(), &raw,
      SQLITE_OPEN_READWRITE | SQLITE_OPEN_PRIVATECACHE, nullptr);
  SqliteConnectionHandle connection(raw);
  if (openRc != SQLITE_OK || !connection) {
    std::cerr << "Can't open chart database session: "
              << (raw != nullptr ? sqlite3_errmsg(raw) : "unknown error")
              << "\n";
    return std::nullopt;
  }
  sqlite3_busy_timeout(connection.get(), 1000);
  std::string versionError;
  const auto version = readSqliteUserVersion(connection.get(), versionError);
  if (!version.has_value() || *version != kChartDatabaseSchemaVersion) {
    std::cerr << "Can't use chart database session: "
              << (versionError.empty() ? "unexpected schema version"
                                       : versionError)
              << "\n";
    return std::nullopt;
  }
  // Share read-only database pages with the OS cache. This caps the mapping at
  // 256 MiB, not resident RAM; SQLite falls back to reads when mapping is unavailable.
  if (const auto pragmaError = applySqlitePragmas(
          connection.get(),
          {"PRAGMA journal_mode=WAL", "PRAGMA synchronous=NORMAL",
           "PRAGMA main.mmap_size=268435456"})) {
    std::cerr << "Could not configure chart database session: "
              << *pragmaError << "\n";
  }

  return Session(std::make_unique<Session::Impl>(std::move(connection), scores));
}

const std::filesystem::path &ChartRepository::DatabasePath() const {
  return impl_->databasePath;
}

static bool createFavoritesTable(sqlite3 *db);

static bool createChartMetaTable(sqlite3 *db) {
  bool existingChartMetaTable = false;
  if (!sqliteTableExists(db, "chart_meta", existingChartMetaTable,
                         "checking chart meta table existence")) {
    return false;
  }

  if (!createChartMetaTableSchema(db)) {
    return false;
  }

  if (existingChartMetaTable) {
    if (!migrateChartDatabaseSchema(db)) {
      return false;
    }
  } else if (!setDatabaseUserVersion(db, kChartDatabaseSchemaVersion)) {
    return false;
  }

  const char *indexes[] = {
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_path ON chart_meta(path)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_folder ON chart_meta(folder)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_folder_source "
      "ON chart_meta(folder, source_priority, source_archive_size, path)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_title ON chart_meta(title)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_title_path "
      "ON chart_meta(title, path)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_selector_representative "
      "ON chart_meta(sha256, title COLLATE NOCASE, path, folder)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_selector_title "
      "ON chart_meta(lower(COALESCE(title,'')), "
      "COALESCE(difficulty,0), title COLLATE NOCASE DESC, path DESC, folder, sha256)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_sha256 ON chart_meta(sha256)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_md5 ON chart_meta(md5)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_sha256_source "
      "ON chart_meta(sha256, source_priority, source_archive_size, path)",
      "CREATE INDEX IF NOT EXISTS idx_chart_meta_md5_source "
      "ON chart_meta(md5, source_priority, source_archive_size, path)",
  };
  for (const auto *indexQuery : indexes) {
    if (!execSql(db, indexQuery, "creating chart meta index")) {
      return false;
    }
  }
  return createFavoritesTable(db);
}

static bool createFavoritesTable(sqlite3 *db) {
  const char *query =
      "CREATE TABLE IF NOT EXISTS chart_favorites ("
      "chart_path TEXT PRIMARY KEY,"
      "chart_md5 TEXT NOT NULL DEFAULT '',"
      "chart_sha256 TEXT NOT NULL DEFAULT '',"
      "added_at TEXT DEFAULT CURRENT_TIMESTAMP"
      ")";
  if (!execSql(db, query, "creating chart favorite table")) {
    return false;
  }

  const char *indexes[] = {
      "CREATE INDEX IF NOT EXISTS idx_chart_favorites_added_at "
      "ON chart_favorites(added_at)",
      "CREATE INDEX IF NOT EXISTS idx_chart_favorites_md5 "
      "ON chart_favorites(chart_md5)",
      "CREATE INDEX IF NOT EXISTS idx_chart_favorites_sha256 "
      "ON chart_favorites(chart_sha256)",
  };
  for (const auto *indexQuery : indexes) {
    if (!execSql(db, indexQuery, "creating chart favorite index")) {
      return false;
    }
  }

  return createSongReviewTable(db) && migrateChartDatabaseSchema(db);
}

static bool createSolidArchiveTable(sqlite3 *db) {
  const char *query =
      "CREATE TABLE IF NOT EXISTS solid_archives ("
      "path TEXT PRIMARY KEY,"
      "name TEXT NOT NULL DEFAULT '',"
      "archive_size INTEGER NOT NULL DEFAULT 0,"
      "uncompressed_size INTEGER NOT NULL DEFAULT 0,"
      "file_count INTEGER NOT NULL DEFAULT 0,"
      "mtime_ns INTEGER NOT NULL DEFAULT 0,"
      "updated_at TEXT DEFAULT CURRENT_TIMESTAMP"
      ")";
  if (!execSql(db, query, "creating solid archive table")) {
    return false;
  }

  const char *indexes[] = {
      "CREATE INDEX IF NOT EXISTS idx_solid_archives_name "
      "ON solid_archives(name)",
      "CREATE INDEX IF NOT EXISTS idx_solid_archives_name_path "
      "ON solid_archives(name COLLATE NOCASE, path)",
      "CREATE INDEX IF NOT EXISTS idx_solid_archives_size "
      "ON solid_archives(uncompressed_size)",
  };
  for (const auto *indexQuery : indexes) {
    if (!execSql(db, indexQuery, "creating solid archive index")) {
      return false;
    }
  }
  return true;
}

static bool createChartStateTables(sqlite3 *db) {
  if (db == nullptr) {
    return false;
  }

  bool ok = true;
  ok = createChartMetadataRebuildStateTable(db) && ok;
  ok = createChartScanCheckpointTable(db) && ok;
  ok = createArchiveScanCacheTable(db) && ok;
  return ok;
}

static bool deleteChartMeta(sqlite3 *db, std::filesystem::path path) {
  // std::cout << "Deleting chart: " << path.string() << std::endl;
  chart_storage_identity::ToRelativePath(path);
  auto query = "DELETE FROM chart_meta WHERE path = @path";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "preparing statement to delete a chart",
                                    logSqlErrorText)) {
    return false;
  }
  const auto target = fspath_to_utf8(path);
  SDL_Log("Deleting chart: %s", target.c_str());
  bindSqliteText(stmt, 1, target);
  const int rc = sqlite3_step(stmt);
  if (rc != SQLITE_DONE) {
    logSqlError("deleting a chart", db);
    return false;
  }
  if (sqlite3_changes(db) > 0) {
    chart_repository_detail::BumpLibraryRevision();
  }
  return true;
}

static int deleteChartMetaInDirectory(
    sqlite3 *db, const std::filesystem::path &directory,
    const std::vector<ChartEntry> &retained, bool &changed) {
  const auto root = chart_storage_identity::StoredFolderPathText(directory);
  if (root.empty()) return -1;

  constexpr char separator = std::filesystem::path::preferred_separator;
  const auto descendants = [](std::string path) {
    if (path.back() != separator) path += separator;
    return path;
  };
  const auto prefix = descendants(root);
  std::string upper = prefix;
  ++upper.back(); // The prefix always ends in a path separator.
  std::set<std::string, std::less<>> protectedRoots;
  for (const auto &entry : retained) {
    const auto path = chart_storage_identity::StoredFolderPathText(entry.path);
    if (path.empty()) continue;
    if (path == root || root.starts_with(descendants(path))) return 0;
    if (path.starts_with(prefix)) protectedRoots.insert(path);
  }
  const auto protectedPath = [&](std::string_view path) {
    if (protectedRoots.empty()) return false;
    for (auto end = path.find(separator, prefix.size());
         end != std::string_view::npos; end = path.find(separator, end + 1)) {
      if (protectedRoots.contains(path.substr(0, end))) return true;
    }
    return protectedRoots.contains(path);
  };

  // Walk only the indexed path interval, in bounded batches. Close each
  // cursor before modifying its table, then resume strictly past its last key.
  int removedCharts = 0;
  for (const std::string table : {"chart_meta", "folder", "solid_archives",
                                  "archive_scan_cache"}) {
    constexpr std::size_t batchSize = 512;
    SqliteStatementHandle read, remove;
    if (prepareSqliteStatement(db, "SELECT path FROM " + table +
                                    " WHERE path>?1 AND path<?2 ORDER BY path LIMIT ?3",
                               read) != SQLITE_OK ||
        prepareSqliteStatement(db, "DELETE FROM " + table + " WHERE path=?1",
                               remove) != SQLITE_OK ||
        !bindSqliteText(read.get(), 2, upper) ||
        sqlite3_bind_int(read.get(), 3, batchSize) != SQLITE_OK) {
      return -1;
    }
    const auto erase = [&](const std::string &key) {
      if (sqlite3_reset(remove.get()) != SQLITE_OK ||
          !bindSqliteText(remove.get(), 1, key) ||
          sqlite3_step(remove.get()) != SQLITE_DONE) {
        return false;
      }
      const int count = sqlite3_changes(db);
      if (count > 0) changed = true;
      if (table == "chart_meta") removedCharts += count;
      return true;
    };
    if (!erase(root) || (root != prefix && !erase(prefix))) return -1;
    std::vector<std::string> paths;
    std::string cursor = prefix;
    do {
      paths.clear();
      if (!bindSqliteText(read.get(), 1, cursor)) return -1;
      int rc;
      while ((rc = sqlite3_step(read.get())) == SQLITE_ROW) {
        paths.push_back(sqliteColumnString(read.get(), 0));
        if (paths.back().empty() || paths.back().find('\0') != std::string::npos) {
          return -1;
        }
      }
      if (rc != SQLITE_DONE || sqlite3_reset(read.get()) != SQLITE_OK) return -1;
      for (const auto &path : paths) {
        if (!protectedPath(path) && !erase(path)) return -1;
      }
      if (!paths.empty()) cursor = paths.back();
    } while (paths.size() == batchSize);
  }
  return removedCharts;
}

static bool deleteArchiveRecords(sqlite3 *db,
                                 const std::filesystem::path &archivePath) {
  if (db == nullptr || archivePath.empty()) {
    return false;
  }

  createChartMetaTable(db);
  createSolidArchiveTable(db);
  createArchiveScanCacheTable(db);
  createChartScanCheckpointTable(db);

  int changedCount = 0;
  std::string transactionError;
  SqliteTransactionHandle transaction(db, "BEGIN", transactionError);
  if (!transaction.active()) {
    SDL_Log("Failed to start archive record delete transaction: %s",
            transactionError.c_str());
    return false;
  }
  if (deleteChartMetaInArchive(db, archivePath)) {
    ++changedCount;
  }
  if (deleteSolidArchive(db, archivePath)) {
    ++changedCount;
  }
  if (deleteArchiveScanCache(db, archivePath)) {
    ++changedCount;
  }
  clearChartScanCheckpoint(db);
  if (!transaction.commit(transactionError)) {
    SDL_Log("Failed to commit archive record delete transaction: %s",
            transactionError.c_str());
    return false;
  }

  if (changedCount > 0) {
    chart_repository_detail::BumpLibraryRevision();
  }
  return changedCount > 0;
}

static bool clearChartMeta(sqlite3 *db) {
  std::string error;
  SqliteTransactionHandle transaction(db, "BEGIN", error);
  if (!transaction.active() || !createFolderTableSchema(db) ||
      !createSolidArchiveTable(db) || !createArchiveScanCacheTable(db) ||
      !createChartScanCheckpointTable(db)) {
    return false;
  }

  auto query = "DELETE FROM chart_meta";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "clearing",
                                    logSqlErrorText)) {
    return false;
  }
  int rc = sqlite3_step(stmt);
  if (rc != SQLITE_DONE) {

    logSqlError("clearing", db);
    return false;
  }
  const int chartChanges = sqlite3_changes(db);
  if (!execSql(db, "DELETE FROM chart_scan_pending", "clearing pending scan roots")) return false;
  bool changed = chartChanges > 0;
  if (!execSql(db, "DELETE FROM folder", "clearing folders")) {
    return false;
  }
  changed = sqlite3_changes(db) > 0 || changed;
  if (!execSql(db, "DELETE FROM solid_archives", "clearing solid archives")) {
    return false;
  }
  changed = sqlite3_changes(db) > 0 || changed;
  if (!execSql(db, "DELETE FROM archive_scan_cache",
               "clearing archive scan cache")) {
    return false;
  }
  changed = sqlite3_changes(db) > 0 || changed;
  if (!execSql(db, "DELETE FROM chart_scan_checkpoint",
               "clearing chart scan checkpoint")) {
    return false;
  }
  changed = sqlite3_changes(db) > 0 || changed;
  if (!execSql(db, "DELETE FROM chart_scan_completed_archive",
               "clearing completed archive records")) {
    return false;
  }
  changed = sqlite3_changes(db) > 0 || changed;
  if (!transaction.commit(error)) return false;
  if (changed) {
    chart_repository_detail::BumpLibraryRevision();
  }
  return true;
}

static bool createEntriesTable(sqlite3 *db) {
  // save paths to search for charts
  if (!execSql(db,
               "CREATE TABLE IF NOT EXISTS entries ("
               "path       TEXT primary key,"
               "ios_bookmark TEXT DEFAULT '',"
               "primary_storage_folder INTEGER NOT NULL DEFAULT 0"
               ")",
               "creating entries table")) {
    return false;
  }

  if (!execSqlAllowDuplicateColumn(
          db, "ALTER TABLE entries ADD COLUMN ios_bookmark TEXT DEFAULT ''",
          "migrating entries table")) {
    return false;
  }
  if (!execSqlAllowDuplicateColumn(
          db,
          "ALTER TABLE entries ADD COLUMN primary_storage_folder "
          "INTEGER NOT NULL DEFAULT 0",
          "migrating primary chart storage selection")) {
    return false;
  }
  return true;
}

bool chart_repository_detail::MigrateIOSDocumentsPaths(sqlite3 *db) {
  // Old iOS installations stored the container UUID in primary keys. A read
  // could rebase those paths, but deletes and rescans used the new UUID.
  // Convert in SQLite so a large library needn't be copied into memory.
  const auto storedPath = [](sqlite3_context *context, int, sqlite3_value **args) {
    const auto *text = reinterpret_cast<const char *>(sqlite3_value_text(args[0]));
    if (!text || text[0] != '/' ||
        std::string_view(text).size() !=
            static_cast<std::size_t>(sqlite3_value_bytes(args[0]))) {
      sqlite3_result_value(context, args[0]);
      return;
    }
    try {
      const auto stored = chart_storage_identity::RebaseLegacyIOSDocumentsPath(
          std::filesystem::path(utf8_to_path_t(text)), "Documents");
      if (stored) {
        const auto key = fspath_to_utf8(*stored);
        sqlite3_result_text(context, key.c_str(), -1, SQLITE_TRANSIENT);
      } else {
        sqlite3_result_value(context, args[0]);
      }
    } catch (...) {
      sqlite3_result_error(context, "invalid iOS Documents path", -1);
    }
  };
  std::string error;
  SqliteTransactionHandle transaction(db, "SAVEPOINT ios_documents", error,
      "RELEASE ios_documents", "ROLLBACK TO ios_documents; RELEASE ios_documents");
  if (!transaction.active() || !createEntriesTable(db) ||
      sqlite3_create_function_v2(db, "ios_path", 1,
          SQLITE_UTF8 | SQLITE_DETERMINISTIC | SQLITE_DIRECTONLY, nullptr,
          storedPath, nullptr, nullptr, nullptr) != SQLITE_OK) {
    return false;
  }
  const auto unregister = makeScopeExit([&] {
    sqlite3_create_function_v2(db, "ios_path", 1, SQLITE_UTF8, nullptr,
                               nullptr, nullptr, nullptr, nullptr);
  });

  // A previous update may already have inserted another spelling of a key.
  // Keep the canonical row, merging any user choices before removing aliases.
  struct PathTable {
    const char *table;
    const char *key = "path";
    const char *added = nullptr;
  };
  const PathTable paths[] = {
      {"chart_meta", "path", "add_date"},
      {"folder", "path", "adddate"},
      {"chart_favorites", "chart_path"},
      {"solid_archives"},
      {"archive_scan_cache"},
      {"chart_meta_rebuild_add_dates", "path", "add_date"},
      {"entries"},
  };
  const std::string legacy = " GLOB '/*/Containers/Data/Application/*/Documents*'";
  for (const auto &[table, key, added] : paths) {
    bool exists = false;
    if (!sqliteTableExists(db, table, exists, "checking iOS path table")) {
      return false;
    }
    if (!exists) continue;
    const std::string name(table);
    const std::string column(key);
    std::string sql = "UPDATE OR IGNORE " + name + " SET " + column +
                      "=ios_path(" + column + ")";
    if (name == "chart_meta") sql += ", folder=ios_path(folder)";
    sql += " WHERE " + column + legacy;
    if (name == "chart_meta") sql += " OR folder" + legacy;
    sql += ";";
    // After UPDATE OR IGNORE, only aliases whose target already exists
    // need their original added date or bookmark merged into that target.
    if (added) {
      const std::string date(added);
      sql += "UPDATE " + name + " AS dest SET " + date + "=old.first_added "
             "FROM (SELECT ios_path(path) AS key, MIN(" + date + ") AS first_added "
             "FROM " + name + " WHERE path" + legacy + " AND " + date + ">0 "
             "GROUP BY ios_path(path)) AS old WHERE dest.path=old.key AND "
             "(dest." + date + "=0 OR dest." + date + ">old.first_added);";
    } else if (name == "entries") {
      sql += "UPDATE entries AS e SET "
             "primary_storage_folder=MAX(e.primary_storage_folder,old.selected),"
             "ios_bookmark=COALESCE(NULLIF(e.ios_bookmark,''),old.bookmark,'') "
             "FROM (SELECT ios_path(path) AS key, MAX(primary_storage_folder) AS selected,"
             "MAX(ios_bookmark) AS bookmark FROM entries GROUP BY ios_path(path) "
             "HAVING COUNT(*)>1) AS old WHERE e.path=old.key;";
    }
    sql += "DELETE FROM " + name + " AS old WHERE " + column + legacy +
           " AND old." + column + " != ios_path(old." + column + ") AND EXISTS("
           "SELECT 1 FROM " + name + " AS current WHERE current." + column +
           "=ios_path(old." + column + "))";
    if (!execSql(db, sql.c_str(), "repairing iOS Documents keys")) {
      return false;
    }
  }
  // SaveUnzipRecovery replaces the claim for a folder as one unit. An app
  // container change could instead insert a new row under a different UUID.
  // Keep the last insertion, including its exact marker key and delete flag.
  bool exists = false;
  if (!sqliteTableExists(db, "archive_unzip_recovery", exists, "checking unzip journal") ||
      (exists && !execSql(db,
          "DELETE FROM archive_unzip_recovery WHERE rowid NOT IN ("
          "SELECT MAX(rowid) FROM archive_unzip_recovery GROUP BY ios_path(output_folder));"
          "UPDATE archive_unzip_recovery SET "
          "output_folder=ios_path(output_folder),archive_path=ios_path(archive_path)",
          "repairing iOS unzip paths"))) {
    return false;
  }
  // The checkpoint signature covers the old root names.
  if (!clearChartScanCheckpoint(db) || !transaction.commit(error)) {
    return false;
  }
  BumpLibraryRevision();
  return true;
}

bool chart_repository_detail::EnsureCoreSchema(sqlite3 *database) {
  return createChartMetaTable(database) && createFolderTableSchema(database) &&
         createSolidArchiveTable(database) &&
         createFavoritesTable(database) && createEntriesTable(database) &&
         createChartStateTables(database) &&
         execSql(database,
                 "CREATE TABLE IF NOT EXISTS archive_unzip_recovery ("
                 "output_folder TEXT PRIMARY KEY, archive_path TEXT NOT NULL, "
                 "archive_key TEXT NOT NULL, delete_original INTEGER NOT NULL)",
                 "creating unzip recovery journal");
}

static bool insertEntry(sqlite3 *db, const std::filesystem::path &path,
                        const std::string &iosBookmark) {
  if (!createChartScanCheckpointTable(db)) return false;
  auto query = "INSERT INTO entries ("
               "path,"
               "ios_bookmark"
               ") VALUES("
               "@path,"
               "@ios_bookmark"
               ") ON CONFLICT(path) DO UPDATE SET "
               "ios_bookmark = excluded.ios_bookmark";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "preparing statement to insert an entry",
                                    logSqlErrorText)) {
    return false;
  }
  const std::string pathText =
      storedEntryPathForResolvedPath(db, path, false)
          .value_or(chart_storage_identity::StoredPathText(path));
  bindSqliteText(stmt, 1, pathText);
  bindSqliteText(stmt, 2, iosBookmark);
  int rc = sqlite3_step(stmt);
  if (rc != SQLITE_DONE) {
    logSqlError("inserting an entry", db);
    return false;
  }
  // Appending a root does not invalidate another archive's physical identity.
  // Remove only obsolete positional cursors that cannot identify an archive.
  if (!execSql(db, "DELETE FROM chart_scan_checkpoint WHERE phase != 'archive' "
                   "OR (archive_path = '' AND scan_signature = '')",
               "discarding obsolete chart scan position")) return false;
  chart_repository_detail::BumpLibraryRevision();
  return true;
}

struct StoredChartEntry {
  ChartEntry entry;
  std::string storedPath;
  bool storedSelected = false;
};

static bool readStoredEntries(sqlite3 *db,
                              std::vector<StoredChartEntry> &entries) {
  auto query = "SELECT "
               "rowid,"
               "path,"
               "COALESCE(ios_bookmark, ''),"
               "COALESCE(primary_storage_folder, 0)"
               " FROM entries ORDER BY rowid";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "getting all entries",
                                    logSqlErrorText)) {
    return false;
  }
  int status;
  while ((status = sqlite3_step(stmt)) == SQLITE_ROW) {
    StoredChartEntry stored;
    stored.storedPath = sqliteColumnString(stmt, 1);
    std::filesystem::path path(utf8_to_path_t(stored.storedPath));
    if (!path.empty()) {
      chart_storage_identity::ToAbsolutePath(path);
    }
    stored.entry.path = fspath_to_path_t(path);
    stored.entry.iosBookmark = sqliteColumnString(stmt, 2);
    stored.storedSelected = sqlite3_column_int(stmt, 3) != 0;
#if TARGET_OS_ANDROID
    RegisterAndroidChartFolder(path, stored.entry.iosBookmark);
#endif
    entries.push_back(std::move(stored));
  }
  return status == SQLITE_DONE;
}

std::filesystem::path ChartRepository::DefaultBmsFolderPath() {
  return Utils::GetDocumentsPath("BMS");
}

bool ChartRepository::IsDefaultBmsFolderPath(
    const std::filesystem::path &path) {
  return !path.empty() &&
         path.lexically_normal() ==
             DefaultBmsFolderPath().lexically_normal();
}

static bool isAndroidTreeVirtualPath(const std::filesystem::path &path) {
  const auto normalized = path.lexically_normal();
  const auto first = normalized.begin();
  return first != normalized.end() &&
         first->generic_string() == "@androidtree@";
}

static bool isPrimaryStorageEligible(const std::filesystem::path &path) {
#if TARGET_OS_ANDROID
  // Match the publisher's private same-volume staging policy before offering
  // this folder or restoring a previously selected download destination.
  if (downloads::publicationTransactionRoot(path / "BMSSEARCH").empty()) return false;
#endif
  return !path.empty() &&
         !ChartRepository::IsDefaultBmsFolderPath(path) &&
         !isAndroidTreeVirtualPath(path) &&
         !archive_source::isReference(path.lexically_normal());
}

static std::optional<std::string> storedEntryPathForResolvedPath(
    sqlite3 *db, const std::filesystem::path &path,
    bool requirePrimaryStorageEligibility) {
  const auto normalizedTarget = path.lexically_normal();
  std::vector<StoredChartEntry> storedEntries;
  if (!readStoredEntries(db, storedEntries)) return std::nullopt;
  const auto target = std::find_if(
      storedEntries.begin(), storedEntries.end(),
      [&normalizedTarget, requirePrimaryStorageEligibility](const auto &stored) {
        const auto resolvedPath =
            std::filesystem::path(stored.entry.path).lexically_normal();
        return resolvedPath == normalizedTarget &&
               (!requirePrimaryStorageEligibility ||
                isPrimaryStorageEligible(resolvedPath));
      });
  return target == storedEntries.end()
             ? std::nullopt
             : std::optional<std::string>(target->storedPath);
}

static bool writePrimaryStorageSelection(
    sqlite3 *db, const std::optional<std::string> &storedPath) {
  const std::string query = storedPath
                                ? "UPDATE entries SET "
                                  "primary_storage_folder = CASE WHEN "
                                  "path = @selected_path THEN 1 ELSE 0 END"
                                : "UPDATE entries SET "
                                  "primary_storage_folder = 0";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(
          db, query, stmt, "updating primary chart storage folder",
          logSqlErrorText)) {
    return false;
  }
  if (storedPath) {
    bindSqliteText(stmt, 1, *storedPath);
  }
  if (sqlite3_step(stmt) != SQLITE_DONE) {
    logSqlError("updating primary chart storage folder", db);
    return false;
  }
  return true;
}

static bool normalizePrimaryStorageEntry(sqlite3 *db,
                                          std::vector<ChartEntry> *entries) {
  std::vector<StoredChartEntry> storedEntries;
  if (!readStoredEntries(db, storedEntries)) return false;
  std::optional<std::size_t> selectedIndex;
  std::optional<std::size_t> firstEligibleIndex;
  for (std::size_t index = 0; index < storedEntries.size(); ++index) {
    auto &stored = storedEntries[index];
    stored.entry.primaryStorageEligible = isPrimaryStorageEligible(
        std::filesystem::path(stored.entry.path));
    if (!stored.entry.primaryStorageEligible) {
      continue;
    }
    if (!firstEligibleIndex) {
      firstEligibleIndex = index;
    }
    if (!selectedIndex && stored.storedSelected) {
      selectedIndex = index;
    }
  }
  if (!selectedIndex) {
    selectedIndex = firstEligibleIndex;
  }

  bool selectionNeedsUpdate = false;
  for (std::size_t index = 0; index < storedEntries.size(); ++index) {
    const bool shouldBeSelected = selectedIndex && *selectedIndex == index;
    storedEntries[index].entry.primaryStorageFolder = shouldBeSelected;
    selectionNeedsUpdate =
        selectionNeedsUpdate ||
        storedEntries[index].storedSelected != shouldBeSelected;
  }
  if (selectionNeedsUpdate &&
      !writePrimaryStorageSelection(
          db, selectedIndex ? std::optional<std::string>(
                                  storedEntries[*selectedIndex].storedPath)
                            : std::nullopt)) {
    return false;
  }

  if (entries != nullptr) {
    entries->clear();
    entries->reserve(storedEntries.size());
    for (auto &stored : storedEntries) {
      entries->push_back(std::move(stored.entry));
    }
  }
  return true;
}

static std::vector<ChartEntry> selectAllEntries(sqlite3 *db) {
  std::vector<ChartEntry> entries;
  if (!normalizePrimaryStorageEntry(db, &entries)) {
    return {};
  }
  return entries;
}

static bool setPrimaryStorageEntry(sqlite3 *db,
                                    const std::filesystem::path &path) {
  std::string transactionError;
  SqliteTransactionHandle transaction(db, "BEGIN", transactionError);
  if (!transaction.active()) {
    return false;
  }
  if (!normalizePrimaryStorageEntry(db, nullptr)) {
    return false;
  }
  const auto storedPath =
      storedEntryPathForResolvedPath(db, path, true);
  if (!storedPath || !writePrimaryStorageSelection(db, storedPath)) {
    return false;
  }
  return transaction.commit(transactionError);
}

static std::optional<ChartEntry> selectPrimaryStorageEntry(sqlite3 *db) {
  const auto entries = selectAllEntries(db);
  const auto selected = std::find_if(
      entries.begin(), entries.end(), [](const ChartEntry &entry) {
        return entry.primaryStorageEligible && entry.primaryStorageFolder;
      });
  return selected == entries.end() ? std::nullopt
                                   : std::optional<ChartEntry>(*selected);
}

static std::vector<ChartEntry> selectEffectiveEntries(sqlite3 *db) {
  auto entries = selectAllEntries(db);

#if TARGET_OS_ANDROID
  bool hasDefaultEntry = false;
  for (auto &entry : entries) {
    if (ChartRepository::IsDefaultBmsFolderPath(
            std::filesystem::path(entry.path))) {
      entry.removable = false;
      hasDefaultEntry = true;
    }
  }

  const auto defaultPath = ChartRepository::DefaultBmsFolderPath();
  std::error_code errorCode;
  if (!Utils::EnsureDirectoryExists(defaultPath, errorCode)) {
    SDL_Log("Failed to create default BMS folder %s: %s",
            fspath_to_utf8(defaultPath).c_str(), errorCode.message().c_str());
  }

  if (!hasDefaultEntry) {
    entries.push_back({
        .path = fspath_to_path_t(defaultPath),
        .iosBookmark = "",
        .removable = false,
    });
  }
#endif

  return entries;
}

static bool deleteEntry(sqlite3 *db, const std::filesystem::path &path,
                        bool &changed) {
  if (path.empty()) return false;
  std::vector<StoredChartEntry> entries;
  if (!readStoredEntries(db, entries)) return false;
  const auto target = chart_storage_identity::StoredFolderPathText(path);
  const auto found = std::find_if(entries.begin(), entries.end(),
                                  [&](const auto &entry) {
    return chart_storage_identity::StoredFolderPathText(entry.entry.path) ==
           target;
  });
  if (found == entries.end()) return true;
  SqliteStatementHandle stmt;
  if (prepareSqliteStatement(db, "DELETE FROM entries WHERE path=?", stmt) !=
          SQLITE_OK ||
      !bindSqliteText(stmt.get(), 1, found->storedPath) ||
      sqlite3_step(stmt.get()) != SQLITE_DONE || sqlite3_changes(db) != 1) {
    return false;
  }
  changed = true;
  return true;
}

static bool clearEntries(sqlite3 *db) {
  createChartScanCheckpointTable(db);
  auto query = "DELETE FROM entries";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "clearing",
                                    logSqlErrorText)) {
    return false;
  }
  int rc = sqlite3_step(stmt);
  if (rc != SQLITE_DONE) {
    logSqlError("clearing", db);
    return false;
  }
  if (sqlite3_changes(db) > 0) {
    clearChartScanCheckpoint(db);
    chart_repository_detail::BumpLibraryRevision();
  }
  return true;
}

ChartRepository::ChartRepository()
    : ChartRepository(Utils::GetDocumentsPath("db") / "chart.db") {}

ChartRepository::ChartRepository(std::filesystem::path databasePath)
    : impl_(std::make_unique<Impl>(std::move(databasePath))) {
  chart_storage_identity::ConfigureArchiveCachePathNormalization();
  archive_file::setArchiveIndexCacheDirectory(
#if TARGET_OS_ANDROID
      std::filesystem::temp_directory_path() / "archive-index");
#else
      Utils::GetDocumentsPath("db") / "archive-index");
#endif
}

ChartRepository::~ChartRepository() = default;
