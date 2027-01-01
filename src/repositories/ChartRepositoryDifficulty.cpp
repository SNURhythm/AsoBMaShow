// Fill out your copyright notice in the Description page of Project Settings.

#include "ChartRepository.h"
#include "ChartRepositoryInternal.h"
#include "../BmsMetadataText.h"
#include "ChartMetaSql.h"
#include "ChartMembershipActivity.h"
#include "ChartSqlExpressions.h"
#include "ChartStorageIdentity.h"
#include "../LongNoteModeUtils.h"
#include "ScoreRepository.h"
#include "ScoreCacheQueries.h"
#include "SqliteRAII.h"
#include "../Utils.h"
#include "../yoga/lib/nlohmann/json.hpp"
#include <SDL3/SDL.h>
#include "../path.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace {
using asobmshow::bms_metadata::normalizedHash;

struct UnambiguousHashEvidence {
  std::string value;
  bool conflicting = false;

  void observe(const std::string &candidate) {
    const std::string normalized = normalizedHash(candidate);
    if (normalized.empty()) {
      return;
    }
    if (value.empty()) {
      value = normalized;
    } else if (value != normalized) {
      conflicting = true;
    }
  }

  void merge(const UnambiguousHashEvidence &other) {
    observe(other.value);
    conflicting = conflicting || other.conflicting;
  }

  [[nodiscard]] std::string resolved() const {
    return conflicting ? std::string() : value;
  }
};

struct ChartHashEvidence {
  UnambiguousHashEvidence sha256;
  UnambiguousHashEvidence md5;

  void observeMatchingCandidate(
      const course_identity::ChartIdentity &stored,
      const course_identity::ChartIdentity &candidate) {
    const course_identity::ChartIdentity normalizedStored{
        .sha256 = normalizedHash(stored.sha256),
        .md5 = normalizedHash(stored.md5),
    };
    const course_identity::ChartIdentity normalizedCandidate{
        .sha256 = normalizedHash(candidate.sha256),
        .md5 = normalizedHash(candidate.md5),
    };
    if (normalizedStored.sha256.empty() &&
        !normalizedStored.md5.empty() &&
        normalizedCandidate.md5 == normalizedStored.md5) {
      sha256.observe(normalizedCandidate.sha256);
    }
    if (normalizedStored.md5.empty() &&
        !normalizedStored.sha256.empty() &&
        normalizedCandidate.sha256 == normalizedStored.sha256) {
      md5.observe(normalizedCandidate.md5);
    }
  }

  void enrichMissing(course_identity::ChartIdentity &stored) const {
    if (stored.sha256.empty()) {
      stored.sha256 = sha256.resolved();
    }
    if (stored.md5.empty()) {
      stored.md5 = md5.resolved();
    }
  }

  void merge(const ChartHashEvidence &other) {
    sha256.merge(other.sha256);
    md5.merge(other.md5);
  }
};

using ChartHashEvidenceLookup =
    std::unordered_map<std::string, ChartHashEvidence>;

std::string chartLookupKey(const std::string &kind, const std::string &hash) {
  return hash.empty() ? "" : kind + ":" + hash;
}

std::string missingCounterpartEvidenceKey(
    const course_identity::ChartIdentity &stored,
    const std::string &keyPrefix = "") {
  const std::string sha256 = normalizedHash(stored.sha256);
  const std::string md5 = normalizedHash(stored.md5);
  if (sha256.empty() && !md5.empty()) {
    return keyPrefix + chartLookupKey("md5", md5);
  }
  if (md5.empty() && !sha256.empty()) {
    return keyPrefix + chartLookupKey("sha256", sha256);
  }
  return {};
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
bool sqliteTableExists(sqlite3 *db, const char *tableName, bool &exists,
                       const char *context) {
  if (const auto error = querySqliteTableExists(db, tableName, exists)) {
    logSqlErrorText(context, *error);
    return false;
  }
  return true;
}

int columnInt(sqlite3_stmt *stmt, int idx) {
  return sqlite3_column_type(stmt, idx) == SQLITE_NULL
             ? 0
             : sqlite3_column_int(stmt, idx);
}

std::string columnString(sqlite3_stmt *stmt, int idx) {
  return sqliteColumnString(stmt, idx);
}

std::string serializeCourseTrophies(
    const std::vector<difficulty_table::Trophy> &trophies) {
  nlohmann::json value = nlohmann::json::array();
  for (const auto &trophy : trophies) {
    value.push_back({{"name", trophy.name},
                     {"missrate", trophy.missRate},
                     {"scorerate", trophy.scoreRate}});
  }
  return value.dump();
}

std::vector<difficulty_table::Trophy>
deserializeCourseTrophies(const std::string &text) {
  std::vector<difficulty_table::Trophy> result;
  const auto value = nlohmann::json::parse(text, nullptr, false);
  if (!value.is_array()) return result;
  result.reserve(value.size());
  for (const auto &item : value) {
    if (!item.is_object()) continue;
    result.push_back({
        .name = item.value("name", std::string()),
        .missRate = item.value("missrate", 0.0),
        .scoreRate = item.value("scorerate", 0.0),
    });
  }
  return result;
}
bool clearDifficultyTableContent(sqlite3 *db, int tableId) {
  auto deleteCourseEntries =
      "DELETE FROM difficulty_course_entries WHERE course_id IN "
      "(SELECT id FROM difficulty_courses WHERE table_id = @table_id)";
  SqliteStatementHandle stmt;
  int rc = prepareSqliteStatement(db, deleteCourseEntries, stmt);
  if (rc != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);
  rc = sqlite3_step(stmt.get());
  if (rc != SQLITE_DONE) {
    return false;
  }

  auto deleteCourses =
      "DELETE FROM difficulty_courses WHERE table_id = @table_id";
  rc = prepareSqliteStatement(db, deleteCourses, stmt);
  if (rc != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);
  rc = sqlite3_step(stmt.get());
  if (rc != SQLITE_DONE) {
    return false;
  }

  auto deleteEntries =
      "DELETE FROM difficulty_table_entries WHERE table_id = @table_id";
  rc = prepareSqliteStatement(db, deleteEntries, stmt);
  if (rc != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);
  rc = sqlite3_step(stmt.get());
  return rc == SQLITE_DONE;
}

static bool backfillDifficultyCourseKeys(sqlite3 *db) {
  const char *query =
      "SELECT dc.id, dc.constraint_json, dce.id, dce.sha256, dce.md5 "
      "FROM difficulty_courses dc "
      "LEFT JOIN difficulty_course_entries dce ON dce.course_id = dc.id "
      "WHERE COALESCE(TRIM(dc.course_key), '') = '' "
      "ORDER BY dc.table_id, dc.sort_order, dc.id, dce.sort_order, dce.id";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "reading blank difficulty course keys",
                                    logSqlErrorText)) {
    return false;
  }

  std::vector<course_identity::Definition> definitions;
  course_identity::Definition current;
  const auto retainCurrentCourse = [&]() {
    if (current.courseId <= 0) {
      return;
    }
    definitions.push_back(std::move(current));
    current = {};
  };

  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
    const int courseId = columnInt(stmt.get(), 0);
    if (courseId != current.courseId) {
      retainCurrentCourse();
      current.courseId = courseId;
      current.constraintJson = columnString(stmt.get(), 1);
    }
    if (sqlite3_column_type(stmt.get(), 2) != SQLITE_NULL) {
      current.charts.push_back({.sha256 = columnString(stmt.get(), 3),
                                .md5 = columnString(stmt.get(), 4)});
    }
  }
  if (rc != SQLITE_DONE) {
    return false;
  }
  retainCurrentCourse();

  const char *updateQuery =
      "UPDATE difficulty_courses SET course_key = @course_key "
      "WHERE id = @course_id AND COALESCE(TRIM(course_key), '') = ''";
  SqliteStatementHandle updateStmt;
  if (!prepareSqliteStatementLogged(db, updateQuery, updateStmt,
                                    "backfilling difficulty course keys",
                                    logSqlErrorText)) {
    return false;
  }
  for (const auto &definition : definitions) {
    const std::string courseKey = course_identity::makeCourseKey(
        definition.charts, definition.constraintJson);
    if (courseKey.empty()) {
      continue;
    }
    sqlite3_reset(updateStmt.get());
    sqlite3_clear_bindings(updateStmt.get());
    bindSqliteText(updateStmt.get(), 1, courseKey);
    sqlite3_bind_int(updateStmt.get(), 2, definition.courseId);
    if (sqlite3_step(updateStmt.get()) != SQLITE_DONE) {
      return false;
    }
  }
  return true;
}

bool ensureDifficultySchema(sqlite3 *db) {
  const char *createTables[] = {
      "CREATE TABLE IF NOT EXISTS difficulty_tables ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "name TEXT NOT NULL,"
      "symbol TEXT NOT NULL,"
      "data_url TEXT NOT NULL DEFAULT '',"
      "source_url TEXT NOT NULL DEFAULT '',"
      "updated_at TEXT,"
      "UNIQUE(name, symbol, source_url)"
      ")",
      // A NULL registration records an explicit local removal. No row means
      // the source is unknown, including tables from older app versions.
      "CREATE TABLE IF NOT EXISTS local_difficulty_sources ("
      "source_url TEXT PRIMARY KEY, table_id INTEGER, fingerprint TEXT NOT NULL"
      ")",
      "CREATE TABLE IF NOT EXISTS difficulty_table_entries ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "table_id INTEGER NOT NULL,"
      "level TEXT NOT NULL DEFAULT '',"
      "md5 TEXT NOT NULL DEFAULT '',"
      "sha256 TEXT NOT NULL DEFAULT '',"
      "title TEXT,"
      "subtitle TEXT,"
      "artist TEXT,"
      "subartist TEXT,"
      "url TEXT,"
      "url_diff TEXT,"
      "org_md5 TEXT,"
      "sort_order INTEGER NOT NULL DEFAULT 0"
      ")",
      "CREATE TABLE IF NOT EXISTS difficulty_courses ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "table_id INTEGER NOT NULL,"
      "name TEXT NOT NULL,"
      "group_name TEXT NOT NULL DEFAULT '',"
      "level TEXT NOT NULL DEFAULT '',"
      "constraint_json TEXT NOT NULL DEFAULT '[]',"
      "trophy_json TEXT NOT NULL DEFAULT '[]',"
      "course_key TEXT NOT NULL DEFAULT '',"
      "sort_order INTEGER NOT NULL DEFAULT 0"
      ")",
      "CREATE TABLE IF NOT EXISTS retired_difficulty_courses ("
      "course_id INTEGER PRIMARY KEY,"
      "table_id INTEGER NOT NULL,"
      "course_key TEXT NOT NULL,"
      "name TEXT NOT NULL,"
      "group_name TEXT NOT NULL,"
      "constraint_json TEXT NOT NULL,"
      "charts_json TEXT NOT NULL"
      ")",
      "CREATE TABLE IF NOT EXISTS difficulty_course_entries ("
      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
      "course_id INTEGER NOT NULL,"
      "level TEXT NOT NULL DEFAULT '',"
      "md5 TEXT NOT NULL DEFAULT '',"
      "sha256 TEXT NOT NULL DEFAULT '',"
      "title TEXT,"
      "subtitle TEXT,"
      "artist TEXT,"
      "subartist TEXT,"
      "url TEXT,"
      "url_diff TEXT,"
      "org_md5 TEXT,"
      "sort_order INTEGER NOT NULL DEFAULT 0"
      ")",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_table_level "
      "ON difficulty_table_entries(table_id, level)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_table_sort_order "
      "ON difficulty_table_entries(table_id, sort_order)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_table_level_sort_order "
      "ON difficulty_table_entries(table_id, level, sort_order)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_table_sha256 "
      "ON difficulty_table_entries(table_id, sha256)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_table_md5 "
      "ON difficulty_table_entries(table_id, md5)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_md5 "
      "ON difficulty_table_entries(md5)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_entries_sha256 "
      "ON difficulty_table_entries(sha256)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_courses_group "
      "ON difficulty_courses(table_id, group_name)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_courses_table_sort_order "
      "ON difficulty_courses(table_id, sort_order, id)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_courses_group_sort_order "
      "ON difficulty_courses(table_id, group_name, sort_order, id)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_course_entries_course "
      "ON difficulty_course_entries(course_id)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_course_entries_course_sort_order "
      "ON difficulty_course_entries(course_id, sort_order, id)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_course_entries_course_sha256 "
      "ON difficulty_course_entries(course_id, sha256)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_course_entries_course_md5 "
      "ON difficulty_course_entries(course_id, md5)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_course_entries_md5 "
      "ON difficulty_course_entries(md5)",
      "CREATE INDEX IF NOT EXISTS idx_difficulty_course_entries_sha256 "
      "ON difficulty_course_entries(sha256)",
  };

  for (const auto *query : createTables) {
    if (!execSql(db, query, "creating difficulty table schema")) {
      return false;
    }
  }
  const char *courseEntryMigrations[] = {
      "ALTER TABLE difficulty_course_entries ADD COLUMN title TEXT",
      "ALTER TABLE difficulty_course_entries ADD COLUMN subtitle TEXT",
      "ALTER TABLE difficulty_course_entries ADD COLUMN artist TEXT",
      "ALTER TABLE difficulty_course_entries ADD COLUMN subartist TEXT",
      "ALTER TABLE difficulty_course_entries ADD COLUMN url TEXT",
      "ALTER TABLE difficulty_course_entries ADD COLUMN url_diff TEXT",
      "ALTER TABLE difficulty_course_entries ADD COLUMN org_md5 TEXT",
  };
  for (const auto *query : courseEntryMigrations) {
    if (!execSqlAllowDuplicateColumn(
            db, query, "migrating difficulty course entry schema")) {
      return false;
    }
  }
  if (!execSqlAllowDuplicateColumn(
          db, "ALTER TABLE difficulty_table_entries ADD COLUMN org_md5 TEXT",
          "migrating difficulty table entry schema")) {
    return false;
  }
  if (!execSqlAllowDuplicateColumn(
          db,
          "ALTER TABLE difficulty_courses "
          "ADD COLUMN course_key TEXT NOT NULL DEFAULT ''",
          "migrating difficulty course key schema")) {
    return false;
  }
  if (!execSqlAllowDuplicateColumn(
          db,
          "ALTER TABLE difficulty_courses "
          "ADD COLUMN trophy_json TEXT NOT NULL DEFAULT '[]'",
          "migrating difficulty course trophy schema")) {
    return false;
  }
  if (!execSql(db,
               "CREATE INDEX IF NOT EXISTS idx_difficulty_courses_key "
               "ON difficulty_courses(course_key)",
               "creating difficulty course key index")) {
    return false;
  }
  return backfillDifficultyCourseKeys(db);
}

} // namespace


bool chart_repository_detail::EnsureDifficultySchema(sqlite3 *database) {
  return ensureDifficultySchema(database);
}

namespace {
bool replaceDifficultyTable(sqlite3 *database,
                            const difficulty_table::Document &document,
                            const std::string &fingerprint, bool automatic);

bool needsLocalDifficultyTable(sqlite3 *db, const std::string &source,
                               const std::string &fingerprint) {
  SqliteStatementHandle stmt;
  const char *sql =
      "SELECT s.table_id IS NOT NULL AND "
      "(d.id IS NULL OR s.fingerprint <> ?2) "
      "FROM local_difficulty_sources s LEFT JOIN difficulty_tables d "
      "ON d.id = s.table_id AND d.source_url = s.source_url "
      "WHERE s.source_url = ?1";
  if (prepareSqliteStatement(db, sql, stmt) != SQLITE_OK ||
      !bindSqliteText(stmt.get(), 1, source) ||
      !bindSqliteText(stmt.get(), 2, fingerprint)) {
    return false;
  }
  const int status = sqlite3_step(stmt.get());
  return status == SQLITE_DONE ||
         (status == SQLITE_ROW && sqlite3_column_int(stmt.get(), 0) != 0);
}

bool saveLocalSource(sqlite3 *db, const std::string &source, int tableId,
                     const std::string &fingerprint) {
  if (source.find("://") != std::string::npos || !source.ends_with(".json")) {
    return true;
  }
  SqliteStatementHandle stmt;
  const char *sql =
      "INSERT OR REPLACE INTO local_difficulty_sources "
      "(source_url, table_id, fingerprint) VALUES (?,NULLIF(?,0),?)";
  return prepareSqliteStatement(db, sql, stmt) == SQLITE_OK &&
         bindSqliteText(stmt.get(), 1, source) &&
         sqlite3_bind_int(stmt.get(), 2, tableId) == SQLITE_OK &&
         bindSqliteText(stmt.get(), 3, fingerprint) &&
         sqlite3_step(stmt.get()) == SQLITE_DONE;
}
bool deleteDifficultyTable(sqlite3 *database, int tableId);
std::vector<DifficultyTableInfo> selectDifficultyTables(sqlite3 *database,
                                                        int tableId = 0);
std::vector<DifficultyLevelInfo> selectDifficultyLevels(sqlite3 *database,
                                                        int tableId);
std::vector<DifficultyCourseTableInfo>
selectDifficultyCourseTables(sqlite3 *database);
std::vector<DifficultyCourseGroupInfo>
selectDifficultyCourseGroups(sqlite3 *database, int tableId);
std::vector<DifficultyCourseInfo>
selectDifficultyCourses(sqlite3 *database, int tableId,
                        const std::string *groupName);
std::vector<course_identity::Definition>
selectDifficultyCourseDefinitions(sqlite3 *database);
} // namespace

bool ChartRepository::Session::ReplaceDifficultyTable(
    const difficulty_table::Document &document) {
  return replaceDifficultyTable(impl_->database(), document, "", false);
}

bool ChartRepository::Session::NeedsLocalDifficultyTable(
    const std::string &source, const std::string &fingerprint) {
  return needsLocalDifficultyTable(impl_->database(), source, fingerprint);
}

bool ChartRepository::Session::ReplaceLocalDifficultyTable(
    const difficulty_table::Document &document, const std::string &fingerprint,
    bool automatic) {
  return replaceDifficultyTable(impl_->database(), document, fingerprint,
                                automatic);
}

bool ChartRepository::Session::DeleteDifficultyTable(int tableId) {
  return deleteDifficultyTable(impl_->database(), tableId);
}

std::vector<DifficultyTableInfo>
ChartRepository::Session::SelectDifficultyTables() {
  return selectDifficultyTables(impl_->database());
}

std::optional<DifficultyTableInfo>
ChartRepository::Session::SelectDifficultyTable(int tableId) {
  if (tableId <= 0) return std::nullopt;
  auto tables = selectDifficultyTables(impl_->database(), tableId);
  if (tables.empty()) return std::nullopt;
  return std::move(tables.front());
}

std::vector<std::string> ChartRepository::Session::DifficultyTableSourcesForChart(
    const bms_parser::ChartMeta &meta) {
  auto *db = impl_->database();
  const auto sha256 = normalizedHash(meta.SHA256);
  const auto md5 = normalizedHash(meta.MD5);
  if (sha256.empty() && md5.empty()) return {};
  SqliteStatementHandle stmt;
  const char *query =
      "SELECT DISTINCT dt.source_url FROM difficulty_tables dt "
      "JOIN difficulty_table_entries e ON e.table_id = dt.id "
      "WHERE (?1 <> '' AND e.sha256 = ?1 AND (e.md5 = '' OR e.md5 = ?2)) "
      "OR (?2 <> '' AND e.md5 = ?2 AND e.sha256 = '') "
      "UNION "
      "SELECT dt.source_url FROM difficulty_tables dt "
      "JOIN difficulty_courses c ON c.table_id = dt.id "
      "JOIN difficulty_course_entries e ON e.course_id = c.id "
      "WHERE (?1 <> '' AND e.sha256 = ?1 AND (e.md5 = '' OR e.md5 = ?2)) "
      "OR (?2 <> '' AND e.md5 = ?2 AND e.sha256 = '') "
      "ORDER BY source_url";
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "matching scratchless difficulty tables",
                                    logSqlErrorText)) return {};
  sqlite3_bind_text(stmt.get(), 1, sha256.c_str(), -1, SQLITE_TRANSIENT);
  sqlite3_bind_text(stmt.get(), 2, md5.c_str(), -1, SQLITE_TRANSIENT);
  std::vector<std::string> sources;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    sources.push_back(columnString(stmt.get(), 0));
  }
  return sources;
}

std::vector<DifficultyLevelInfo>
ChartRepository::Session::SelectDifficultyLevels(int tableId) {
  return selectDifficultyLevels(impl_->database(), tableId);
}

std::vector<DifficultyCourseTableInfo>
ChartRepository::Session::SelectDifficultyCourseTables() {
  return selectDifficultyCourseTables(impl_->database());
}

std::vector<DifficultyCourseGroupInfo>
ChartRepository::Session::SelectDifficultyCourseGroups(int tableId) {
  return selectDifficultyCourseGroups(impl_->database(), tableId);
}

std::vector<DifficultyCourseInfo>
ChartRepository::Session::SelectDifficultyCourses(
    int tableId, const std::string &groupName) {
  return selectDifficultyCourses(impl_->database(), tableId, &groupName);
}

std::vector<DifficultyCourseInfo>
ChartRepository::Session::SelectDifficultyCourses(int tableId) {
  return selectDifficultyCourses(impl_->database(), tableId, nullptr);
}

std::vector<course_identity::Definition>
ChartRepository::Session::SelectDifficultyCourseDefinitions() {
  return selectDifficultyCourseDefinitions(impl_->database());
}

namespace {
using RetainedDifficultyCourses = std::vector<course_identity::Definition>;

std::vector<course_identity::ChartIdentity> courseChartIdentities(
    const std::vector<difficulty_table::Chart> &charts) {
  std::vector<course_identity::ChartIdentity> identities;
  identities.reserve(charts.size());
  for (const auto &chart : charts) {
    identities.push_back({.sha256 = chart.sha256, .md5 = chart.md5});
  }
  return identities;
}

std::optional<course_identity::Definition> takeRetainedDifficultyCourse(
    RetainedDifficultyCourses &retainedCourses,
    const course_identity::Definition &definition) {
  const auto retained = std::find_if(
      retainedCourses.begin(), retainedCourses.end(),
      [&](const course_identity::Definition &candidate) {
        return course_identity::sameDefinition(candidate, definition);
      });
  if (retained == retainedCourses.end()) {
    return std::nullopt;
  }
  course_identity::Definition retainedDefinition = std::move(*retained);
  retainedCourses.erase(retained);
  return retainedDefinition;
}

int findDifficultyTable(sqlite3 *database, const std::string &name,
                        const std::string &symbol,
                        const std::string &sourceUrl) {
  const char *query =
      "SELECT id FROM difficulty_tables WHERE name = @name AND symbol = "
      "@symbol AND source_url = @source_url";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "looking up difficulty table",
                                    logSqlErrorText)) {
    return 0;
  }
  bindSqliteText(statement.get(), 1, name);
  bindSqliteText(statement.get(), 2, symbol);
  bindSqliteText(statement.get(), 3, sourceUrl);
  return sqlite3_step(statement.get()) == SQLITE_ROW
             ? sqlite3_column_int(statement.get(), 0)
             : 0;
}

int findDifficultyTableBySourceUrl(sqlite3 *database,
                                   const std::string &sourceUrl) {
  if (sourceUrl.empty()) {
    return 0;
  }
  const char *query =
      "SELECT id FROM difficulty_tables WHERE source_url = @source_url "
      "ORDER BY id LIMIT 1";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "looking up difficulty table source URL",
                                    logSqlErrorText)) {
    return 0;
  }
  bindSqliteText(statement.get(), 1, sourceUrl);
  return sqlite3_step(statement.get()) == SQLITE_ROW
             ? sqlite3_column_int(statement.get(), 0)
             : 0;
}

bool readRetainedDifficultyCourses(sqlite3 *database, int tableId,
                                   RetainedDifficultyCourses &courses) {
  const char *query =
      "SELECT dc.id, dc.course_key, dc.name, dc.group_name, "
      "dc.constraint_json, dce.id, dce.md5, dce.sha256 "
      "FROM difficulty_courses dc "
      "LEFT JOIN difficulty_course_entries dce ON dce.course_id = dc.id "
      "WHERE dc.table_id = @table_id "
      "ORDER BY dc.sort_order, dc.id, dce.sort_order, dce.id";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "reading difficulty course identities",
                                    logSqlErrorText)) {
    return false;
  }
  sqlite3_bind_int(statement.get(), 1, tableId);

  course_identity::Definition current;
  const auto retainCurrentCourse = [&]() {
    if (current.courseId > 0) {
      courses.push_back(std::move(current));
      current = {};
    }
  };
  int result = SQLITE_OK;
  while ((result = sqlite3_step(statement.get())) == SQLITE_ROW) {
    const int courseId = sqlite3_column_int(statement.get(), 0);
    if (courseId != current.courseId) {
      retainCurrentCourse();
      current.courseId = courseId;
      current.courseKey = columnString(statement.get(), 1);
      current.name = columnString(statement.get(), 2);
      current.groupName = columnString(statement.get(), 3);
      current.constraintJson = columnString(statement.get(), 4);
    }
    if (sqlite3_column_type(statement.get(), 5) != SQLITE_NULL) {
      current.charts.push_back({.sha256 = columnString(statement.get(), 7),
                                .md5 = columnString(statement.get(), 6)});
    }
  }
  if (result != SQLITE_DONE) {
    return false;
  }
  retainCurrentCourse();
  return true;
}

// Keep the evidence for old numeric IDs outside the selectable catalog. A
// corrected stage sequence cannot safely inherit a shortened course's scores.
bool archiveRemovedCourses(sqlite3 *database, int tableId,
                           const RetainedDifficultyCourses &removed) {
  SqliteStatementHandle statement;
  for (const auto &course : removed) {
    if (course.courseKey.empty()) {
      continue;
    }
    if (!statement.get() && prepareSqliteStatement(
                                database,
                                "INSERT INTO retired_difficulty_courses "
                                "(course_id, table_id, course_key, name, group_name, "
                                "constraint_json, charts_json) VALUES (?,?,?,?,?,?,?)",
                                statement) != SQLITE_OK) {
      return false;
    }
    auto charts = nlohmann::json::array();
    for (const auto &stage : course.charts) {
      charts.push_back({{"md5", stage.md5}, {"sha256", stage.sha256}});
    }
    sqlite3_stmt *stmt = statement.get();
    if (sqlite3_reset(stmt) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 1, course.courseId) != SQLITE_OK ||
        sqlite3_bind_int(stmt, 2, tableId) != SQLITE_OK ||
        !bindSqliteText(stmt, 3, course.courseKey) ||
        !bindSqliteText(stmt, 4, course.name) ||
        !bindSqliteText(stmt, 5, course.groupName) ||
        !bindSqliteText(stmt, 6, course.constraintJson) ||
        !bindSqliteText(stmt, 7, charts.dump()) ||
        sqlite3_step(stmt) != SQLITE_DONE) {
      return false;
    }
  }
  return true;
}

int upsertDifficultyTable(sqlite3 *database,
                          const difficulty_table::Document &document,
                          RetainedDifficultyCourses &retainedCourses) {
  int tableId =
      findDifficultyTableBySourceUrl(database, document.sourceUrl);
  if (tableId <= 0) {
    tableId = findDifficultyTable(database, document.name, document.symbol,
                                  document.sourceUrl);
  }
  if (tableId > 0) {
    if (!readRetainedDifficultyCourses(database, tableId, retainedCourses)) {
      return 0;
    }
    const char *query =
        "UPDATE difficulty_tables SET name = @name, symbol = @symbol, "
        "data_url = @data_url, updated_at = CURRENT_TIMESTAMP WHERE id = @id";
    SqliteStatementHandle statement;
    if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
      return 0;
    }
    bindSqliteText(statement.get(), 1, document.name);
    bindSqliteText(statement.get(), 2, document.symbol);
    bindSqliteText(statement.get(), 3, document.dataUrl);
    sqlite3_bind_int(statement.get(), 4, tableId);
    if (sqlite3_step(statement.get()) != SQLITE_DONE ||
        !clearDifficultyTableContent(database, tableId)) {
      return 0;
    }
    return tableId;
  }

  const char *query =
      "INSERT INTO difficulty_tables "
      "(name, symbol, data_url, source_url, updated_at) "
      "VALUES (@name, @symbol, @data_url, @source_url, CURRENT_TIMESTAMP)";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "inserting difficulty table",
                                    logSqlErrorText)) {
    return 0;
  }
  bindSqliteText(statement.get(), 1, document.name);
  bindSqliteText(statement.get(), 2, document.symbol);
  bindSqliteText(statement.get(), 3, document.dataUrl);
  bindSqliteText(statement.get(), 4, document.sourceUrl);
  return sqlite3_step(statement.get()) == SQLITE_DONE
             ? static_cast<int>(sqlite3_last_insert_rowid(database))
             : 0;
}

bool insertDifficultyEntry(sqlite3 *database, SqliteStatementHandle &statement,
                           bool course, int parentId,
                           const difficulty_table::Chart &chart, int sortOrder) {
  if (!statement.get()) {
    const char *query = course
        ? "INSERT INTO difficulty_course_entries "
          "(course_id, level, md5, sha256, title, subtitle, artist, subartist, "
          "url, url_diff, org_md5, sort_order) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)"
        : "INSERT INTO difficulty_table_entries "
          "(table_id, level, md5, sha256, title, subtitle, artist, subartist, "
          "url, url_diff, org_md5, sort_order) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)";
    if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
      return false;
    }
  }
  sqlite3_stmt *stmt = statement.get();
  return sqlite3_reset(stmt) == SQLITE_OK &&
         sqlite3_bind_int(stmt, 1, parentId) == SQLITE_OK &&
         bindSqliteText(stmt, 2, chart.level) &&
         bindSqliteText(stmt, 3, normalizedHash(chart.md5)) &&
         bindSqliteText(stmt, 4, normalizedHash(chart.sha256)) &&
         bindSqliteText(stmt, 5, chart.title) &&
         bindSqliteText(stmt, 6, chart.subtitle) &&
         bindSqliteText(stmt, 7, chart.artist) &&
         bindSqliteText(stmt, 8, chart.subartist) &&
         bindSqliteText(stmt, 9, chart.url) &&
         bindSqliteText(stmt, 10, chart.urlDiff) &&
         (chart.originalMd5s
              ? bindSqliteText(stmt, 11, nlohmann::json(*chart.originalMd5s).dump())
              : sqlite3_bind_null(stmt, 11) == SQLITE_OK) &&
         sqlite3_bind_int(stmt, 12, sortOrder) == SQLITE_OK &&
         sqlite3_step(stmt) == SQLITE_DONE;
}

int insertDifficultyCourse(sqlite3 *database, int tableId,
                           const difficulty_table::Course &course,
                           const std::string &courseKey, int sortOrder,
                           int retainedCourseId) {
  const bool retainId = retainedCourseId > 0;
  const char *query =
      retainId
          ? "INSERT INTO difficulty_courses "
            "(id, table_id, name, group_name, level, constraint_json, "
            "trophy_json, course_key, sort_order) VALUES (@id, @table_id, "
            "@name, @group_name, @level, @constraint_json, @trophy_json, "
            "@course_key, @sort_order)"
          : "INSERT INTO difficulty_courses "
            "(table_id, name, group_name, level, constraint_json, trophy_json, "
            "course_key, sort_order) VALUES (@table_id, @name, @group_name, "
            "@level, @constraint_json, @trophy_json, @course_key, @sort_order)";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
    return 0;
  }
  int parameter = 1;
  if (retainId) {
    sqlite3_bind_int(statement.get(), parameter++, retainedCourseId);
  }
  sqlite3_bind_int(statement.get(), parameter++, tableId);
  bindSqliteText(statement.get(), parameter++, course.name);
  bindSqliteText(statement.get(), parameter++, course.groupName);
  bindSqliteText(statement.get(), parameter++, course.level);
  bindSqliteText(statement.get(), parameter++, course.constraintJson);
  bindSqliteText(statement.get(), parameter++,
                 serializeCourseTrophies(course.trophies));
  bindSqliteText(statement.get(), parameter++, courseKey);
  sqlite3_bind_int(statement.get(), parameter, sortOrder);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    return 0;
  }
  return retainId ? retainedCourseId
                  : static_cast<int>(sqlite3_last_insert_rowid(database));
}

bool replaceDifficultyTable(sqlite3 *database,
                            const difficulty_table::Document &document,
                            const std::string &fingerprint, bool automatic) {
  const ChartMembershipActivity updating;
  if (!chart_repository_detail::EnsureDifficultySchema(database)) {
    return false;
  }
  if (document.name.empty()) {
    return false;
  }

  std::string transactionError;
  SqliteTransactionHandle transaction(database, "BEGIN", transactionError);
  if (!transaction.active()) {
    SDL_Log("Failed to start difficulty table import transaction: %s",
            transactionError.c_str());
    return false;
  }

  // Check again under the write transaction in case the user removed the
  // source while the directory scanner was parsing it.
  if (automatic &&
      !needsLocalDifficultyTable(database, document.sourceUrl, fingerprint)) {
    return false;
  }
  RetainedDifficultyCourses retainedCourses;
  const int tableId =
      upsertDifficultyTable(database, document, retainedCourses);
  if (tableId <= 0) {
    return false;
  }
  SqliteStatementHandle tableEntries, courseEntries;
  int sortOrder = 0;
  for (const auto &chart : document.charts) {
    if (!insertDifficultyEntry(database, tableEntries, false, tableId, chart,
                               sortOrder++)) {
      return false;
    }
  }

  int courseSortOrder = 0;
  for (const auto &course : document.courses) {
    course_identity::Definition importedDefinition{
        .name = course.name,
        .groupName = course.groupName,
        .constraintJson = course.constraintJson,
        .charts = courseChartIdentities(course.charts),
    };
    const auto retainedCourse =
        takeRetainedDifficultyCourse(retainedCourses, importedDefinition);
    const int retainedCourseId =
        retainedCourse.has_value() ? retainedCourse->courseId : 0;
    std::string courseKey = course_identity::makeCourseKey(
        importedDefinition.charts, importedDefinition.constraintJson);
    if (retainedCourse.has_value() && !retainedCourse->courseKey.empty()) {
      courseKey = retainedCourse->courseKey;
    }
    const int courseId = insertDifficultyCourse(
        database, tableId, course, courseKey, courseSortOrder++,
        retainedCourseId);
    if (courseId <= 0) {
      return false;
    }
    int chartSortOrder = 0;
    for (const auto &chart : course.charts) {
      if (!insertDifficultyEntry(database, courseEntries, true, courseId, chart,
                                 chartSortOrder++)) {
        return false;
      }
    }
  }

  if (!archiveRemovedCourses(database, tableId, retainedCourses) ||
      !saveLocalSource(database, document.sourceUrl, tableId, fingerprint)) {
    return false;
  }
  if (!transaction.commit(transactionError)) {
    SDL_Log("Failed to commit difficulty table import transaction: %s",
            transactionError.c_str());
    return false;
  }
  chart_repository_detail::BumpLibraryRevision();
  SDL_Log("Imported difficulty table %s (%s) from %s", document.name.c_str(),
          document.symbol.c_str(), document.sourceUrl.c_str());
  return true;
}

bool deleteDifficultyTable(sqlite3 *db, int tableId) {
  const ChartMembershipActivity updating;
  if (tableId <= 0 ||
      !chart_repository_detail::EnsureDifficultySchema(db)) {
    return false;
  }

  std::string transactionError;
  SqliteTransactionHandle transaction(db, "BEGIN", transactionError);
  if (!transaction.active()) {
    SDL_Log("Failed to start difficulty table delete transaction: %s",
            transactionError.c_str());
    return false;
  }
  {
    SqliteStatementHandle source;
    if (prepareSqliteStatement(db,
                               "SELECT source_url FROM difficulty_tables WHERE id=?",
                               source) != SQLITE_OK ||
        sqlite3_bind_int(source.get(), 1, tableId) != SQLITE_OK ||
        sqlite3_step(source.get()) != SQLITE_ROW ||
        !saveLocalSource(db, columnString(source.get(), 0), 0, "")) {
      return false;
    }
  }
  RetainedDifficultyCourses removed;
  if (!readRetainedDifficultyCourses(db, tableId, removed) ||
      !archiveRemovedCourses(db, tableId, removed) ||
      !clearDifficultyTableContent(db, tableId)) {
    return false;
  }

  auto query = "DELETE FROM difficulty_tables WHERE id = @id";
  SqliteStatementHandle stmt;
  int rc = prepareSqliteStatement(db, query, stmt);
  if (rc != SQLITE_OK) {
    return false;
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);
  rc = sqlite3_step(stmt.get());
  const bool deleted = rc == SQLITE_DONE && sqlite3_changes(db) > 0;
  if (!deleted) {
    return false;
  }

  if (!transaction.commit(transactionError)) {
    SDL_Log("Failed to commit difficulty table delete transaction: %s",
            transactionError.c_str());
    return false;
  }
  chart_repository_detail::BumpLibraryRevision();
  return true;
}

// OpenSession requires a ready schema. Keep reads independent of migrations
// and course-key repair while a background library writer holds the database.
std::vector<DifficultyTableInfo>
selectDifficultyTables(sqlite3 *db, int tableId) {
  std::string query =
      "SELECT dt.id, dt.name, dt.symbol, dt.source_url, COUNT(dte.id) "
      "FROM difficulty_tables dt "
      "LEFT JOIN difficulty_table_entries dte ON dte.table_id = dt.id ";
  if (tableId > 0) query += "WHERE dt.id = ? ";
  query += "GROUP BY dt.id ORDER BY dt.name COLLATE NOCASE";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting difficulty tables",
                                    logSqlErrorText)) {
    return {};
  }

  if (tableId > 0) sqlite3_bind_int(stmt.get(), 1, tableId);
  std::vector<DifficultyTableInfo> tables;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    DifficultyTableInfo table;
    table.id = columnInt(stmt.get(), 0);
    table.name = columnString(stmt.get(), 1);
    table.symbol = columnString(stmt.get(), 2);
    table.sourceUrl = columnString(stmt.get(), 3);
    table.chartCount = columnInt(stmt.get(), 4);
    tables.push_back(std::move(table));
  }
  return tables;
}

std::vector<DifficultyLevelInfo>
selectDifficultyLevels(sqlite3 *db, int tableId) {
  auto query = "SELECT dte.table_id, dt.name, dt.symbol, dte.level, "
               "COUNT(dte.id), MIN(dte.sort_order) "
               "FROM difficulty_table_entries dte "
               "JOIN difficulty_tables dt ON dt.id = dte.table_id "
               "WHERE dte.table_id = @table_id "
               "GROUP BY dte.table_id, dte.level "
               "ORDER BY MIN(dte.sort_order), dte.level";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting difficulty levels",
                                    logSqlErrorText)) {
    return {};
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);

  std::vector<DifficultyLevelInfo> levels;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    DifficultyLevelInfo level;
    level.tableId = columnInt(stmt.get(), 0);
    level.tableName = columnString(stmt.get(), 1);
    level.tableSymbol = columnString(stmt.get(), 2);
    level.level = columnString(stmt.get(), 3);
    level.chartCount = columnInt(stmt.get(), 4);
    levels.push_back(std::move(level));
  }
  return levels;
}

std::vector<DifficultyCourseTableInfo>
selectDifficultyCourseTables(sqlite3 *db) {
  std::string query =
      "SELECT dc.table_id, dt.name, dt.symbol "
      "FROM difficulty_courses dc "
      "JOIN difficulty_tables dt ON dt.id = dc.table_id "
      "GROUP BY dc.table_id "
      "ORDER BY dt.name COLLATE NOCASE, MIN(dc.sort_order)";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting difficulty course tables",
                                    logSqlErrorText)) {
    return {};
  }

  std::vector<DifficultyCourseTableInfo> tables;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    DifficultyCourseTableInfo table;
    table.tableId = columnInt(stmt.get(), 0);
    table.tableName = columnString(stmt.get(), 1);
    table.tableSymbol = columnString(stmt.get(), 2);
    tables.push_back(std::move(table));
  }
  return tables;
}

std::vector<DifficultyCourseGroupInfo>
selectDifficultyCourseGroups(sqlite3 *db, int tableId) {
  std::string query =
      "SELECT dc.table_id, dt.name, dc.group_name, "
      "COUNT(dc.id), MIN(dc.id), MIN(dc.course_key), MIN(dc.level), "
      "MIN(dc.name), MIN(dc.constraint_json) "
      "FROM difficulty_courses dc "
      "JOIN difficulty_tables dt ON dt.id = dc.table_id "
      "WHERE dc.table_id = @table_id "
      "GROUP BY dc.table_id, dc.group_name "
      "ORDER BY MIN(dc.sort_order), dc.group_name COLLATE NOCASE";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting difficulty course groups",
                                    logSqlErrorText)) {
    return {};
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);

  std::vector<DifficultyCourseGroupInfo> groups;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    DifficultyCourseGroupInfo group;
    group.tableId = columnInt(stmt.get(), 0);
    group.tableName = columnString(stmt.get(), 1);
    group.groupName = columnString(stmt.get(), 2);
    group.courseCount = columnInt(stmt.get(), 3);
    group.singletonCourseId = group.courseCount == 1 ? columnInt(stmt.get(), 4)
                                                     : 0;
    group.singletonCourseKey =
        group.courseCount == 1 ? columnString(stmt.get(), 5) : "";
    group.singletonCourseLevel =
        group.courseCount == 1 ? columnString(stmt.get(), 6) : "";
    group.singletonCourseName =
        group.courseCount == 1 ? columnString(stmt.get(), 7) : "";
    group.singletonCourseConstraintJson =
        group.courseCount == 1 ? columnString(stmt.get(), 8) : "";
    groups.push_back(std::move(group));
  }
  return groups;
}

std::vector<DifficultyCourseInfo>
selectDifficultyCourses(sqlite3 *db, int tableId,
                        const std::string *groupName) {
  std::string query =
      "SELECT dc.id, dc.course_key, dc.table_id, dt.name, dc.group_name, "
      "dc.level, dc.name, dc.constraint_json, dc.trophy_json "
      "FROM difficulty_courses dc "
      "JOIN difficulty_tables dt ON dt.id = dc.table_id "
      "WHERE dc.table_id = @table_id ";
  if (groupName) {
    query += "AND dc.group_name = @group_name ORDER BY dc.sort_order, dc.id";
  } else {
    // Preserve the original group order, including the ungrouped courses.
    query += "ORDER BY MIN(dc.sort_order) OVER (PARTITION BY dc.group_name), "
             "dc.group_name COLLATE NOCASE, dc.sort_order, dc.id";
  }

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting difficulty courses",
                                    logSqlErrorText)) {
    return {};
  }
  sqlite3_bind_int(stmt.get(), 1, tableId);
  if (groupName) bindSqliteText(stmt.get(), 2, *groupName);

  std::vector<DifficultyCourseInfo> courses;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    DifficultyCourseInfo course;
    course.id = columnInt(stmt.get(), 0);
    course.courseKey = columnString(stmt.get(), 1);
    course.tableId = columnInt(stmt.get(), 2);
    course.tableName = columnString(stmt.get(), 3);
    course.groupName = columnString(stmt.get(), 4);
    course.level = columnString(stmt.get(), 5);
    course.name = columnString(stmt.get(), 6);
    course.constraintJson = columnString(stmt.get(), 7);
    course.trophies = deserializeCourseTrophies(columnString(stmt.get(), 8));
    courses.push_back(std::move(course));
  }
  return courses;
}

std::vector<course_identity::Definition>
selectDifficultyCourseDefinitions(sqlite3 *db) {
  bool chartMetaExists = false;
  if (!sqliteTableExists(db, "chart_meta", chartMetaExists,
                         "checking chart metadata for course definitions")) {
    return {};
  }

  const char *query =
      "SELECT dc.id, dc.course_key, dc.name, dc.group_name, "
      "dc.constraint_json, dce.id, dce.sha256, dce.md5, dc.table_id "
      "FROM difficulty_courses dc "
      "LEFT JOIN difficulty_course_entries dce ON dce.course_id = dc.id "
      "ORDER BY dc.table_id, dc.sort_order, dc.id, dce.sort_order, dce.id";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting difficulty course definitions",
                                    logSqlErrorText)) {
    return {};
  }

  struct EntryEvidenceLocation {
    std::size_t definitionIndex = 0;
    std::size_t chartIndex = 0;
    std::string tableEvidenceKey;
    std::string localEvidenceKey;
  };
  struct HashEvidenceRequest {
    int tableId = 0;
    bool matchSha256 = false;
    std::string hash;
  };
  std::vector<course_identity::Definition> definitions;
  std::vector<EntryEvidenceLocation> evidenceLocations;
  std::unordered_map<std::string, HashEvidenceRequest> tableEvidenceRequests;
  std::unordered_map<std::string, HashEvidenceRequest> localEvidenceRequests;
  int rc = SQLITE_OK;
  while ((rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
    const int courseId = columnInt(stmt.get(), 0);
    if (definitions.empty() || definitions.back().courseId != courseId) {
      definitions.push_back({
          .courseId = courseId,
          .courseKey = columnString(stmt.get(), 1),
          .name = columnString(stmt.get(), 2),
          .groupName = columnString(stmt.get(), 3),
          .constraintJson = columnString(stmt.get(), 4),
      });
    }
    if (sqlite3_column_type(stmt.get(), 5) != SQLITE_NULL) {
      auto &definition = definitions.back();
      definition.charts.push_back(
          {.sha256 = normalizedHash(columnString(stmt.get(), 6)),
           .md5 = normalizedHash(columnString(stmt.get(), 7))});
      const auto &stored = definition.charts.back();
      const int tableId = columnInt(stmt.get(), 8);
      const std::string tablePrefix =
          std::to_string(tableId) + ":";
      const std::string tableEvidenceKey =
          missingCounterpartEvidenceKey(stored, tablePrefix);
      const std::string localEvidenceKey =
          missingCounterpartEvidenceKey(stored, "local:");
      if (!tableEvidenceKey.empty()) {
        const bool matchSha256 = !stored.sha256.empty();
        const std::string &hash =
            matchSha256 ? stored.sha256 : stored.md5;
        tableEvidenceRequests.try_emplace(
            tableEvidenceKey,
            HashEvidenceRequest{.tableId = tableId,
                                .matchSha256 = matchSha256,
                                .hash = hash});
        localEvidenceRequests.try_emplace(
            localEvidenceKey,
            HashEvidenceRequest{.matchSha256 = matchSha256, .hash = hash});
        evidenceLocations.push_back({
            .definitionIndex = definitions.size() - 1,
            .chartIndex = definition.charts.size() - 1,
            .tableEvidenceKey = tableEvidenceKey,
            .localEvidenceKey = localEvidenceKey,
        });
      }
    }
  }
  if (rc != SQLITE_DONE) {
    return {};
  }

  ChartHashEvidenceLookup evidenceByHash;
  if (!tableEvidenceRequests.empty()) {
    SqliteStatementHandle tableMd5Stmt;
    SqliteStatementHandle tableSha256Stmt;
    const char *tableMd5Query =
        "SELECT sha256, md5 FROM difficulty_table_entries "
        "WHERE table_id = @table_id AND md5 = @hash "
        "ORDER BY sort_order, id";
    const char *tableSha256Query =
        "SELECT sha256, md5 FROM difficulty_table_entries "
        "WHERE table_id = @table_id AND sha256 = @hash "
        "ORDER BY sort_order, id";
    if (!prepareSqliteStatementLogged(
            db, tableMd5Query, tableMd5Stmt,
            "preparing difficulty table MD5 evidence lookup",
            logSqlErrorText) ||
        !prepareSqliteStatementLogged(
            db, tableSha256Query, tableSha256Stmt,
            "preparing difficulty table SHA-256 evidence lookup",
            logSqlErrorText)) {
      return {};
    }
    for (const auto &[evidenceKey, request] : tableEvidenceRequests) {
      sqlite3_stmt *lookupStmt = request.matchSha256
                                     ? tableSha256Stmt.get()
                                     : tableMd5Stmt.get();
      sqlite3_reset(lookupStmt);
      sqlite3_clear_bindings(lookupStmt);
      sqlite3_bind_int(lookupStmt, 1, request.tableId);
      bindSqliteText(lookupStmt, 2, request.hash);
      const course_identity::ChartIdentity stored =
          request.matchSha256
              ? course_identity::ChartIdentity{.sha256 = request.hash}
              : course_identity::ChartIdentity{.md5 = request.hash};
      while ((rc = sqlite3_step(lookupStmt)) == SQLITE_ROW) {
        evidenceByHash[evidenceKey].observeMatchingCandidate(
            stored,
            {.sha256 = normalizedHash(columnString(lookupStmt, 0)),
             .md5 = normalizedHash(columnString(lookupStmt, 1))});
      }
      if (rc != SQLITE_DONE) {
        return {};
      }
    }
  }

  if (chartMetaExists && !localEvidenceRequests.empty()) {
    SqliteStatementHandle localMd5Stmt;
    SqliteStatementHandle localSha256Stmt;
    const char *localMd5Query =
        "SELECT sha256, md5 FROM chart_meta WHERE md5 = @hash ORDER BY path";
    const char *localSha256Query =
        "SELECT sha256, md5 FROM chart_meta WHERE sha256 = @hash ORDER BY path";
    if (!prepareSqliteStatementLogged(db, localMd5Query, localMd5Stmt,
                                      "preparing local MD5 evidence lookup",
                                      logSqlErrorText) ||
        !prepareSqliteStatementLogged(
            db, localSha256Query, localSha256Stmt,
            "preparing local SHA-256 evidence lookup", logSqlErrorText)) {
      return {};
    }
    for (const auto &[evidenceKey, request] : localEvidenceRequests) {
      sqlite3_stmt *lookupStmt = request.matchSha256
                                     ? localSha256Stmt.get()
                                     : localMd5Stmt.get();
      sqlite3_reset(lookupStmt);
      sqlite3_clear_bindings(lookupStmt);
      bindSqliteText(lookupStmt, 1, request.hash);
      const course_identity::ChartIdentity stored =
          request.matchSha256
              ? course_identity::ChartIdentity{.sha256 = request.hash}
              : course_identity::ChartIdentity{.md5 = request.hash};
      while ((rc = sqlite3_step(lookupStmt)) == SQLITE_ROW) {
        evidenceByHash[evidenceKey].observeMatchingCandidate(
            stored,
            {.sha256 = normalizedHash(columnString(lookupStmt, 0)),
             .md5 = normalizedHash(columnString(lookupStmt, 1))});
      }
      if (rc != SQLITE_DONE) {
        return {};
      }
    }
  }

  for (const auto &location : evidenceLocations) {
    ChartHashEvidence combined;
    if (const auto tableEvidence =
            evidenceByHash.find(location.tableEvidenceKey);
        tableEvidence != evidenceByHash.end()) {
      combined.merge(tableEvidence->second);
    }
    if (const auto localEvidence =
            evidenceByHash.find(location.localEvidenceKey);
        localEvidence != evidenceByHash.end()) {
      combined.merge(localEvidence->second);
    }
    combined.enrichMissing(definitions[location.definitionIndex]
                               .charts[location.chartIndex]);
  }
  return definitions;
}
} // namespace
