// Fill out your copyright notice in the Description page of Project Settings.

#include "ChartRepository.h"
#include "../goals/GoalRecommendationQuery.h"
#include "../BeatorajaClearType.h"
#include "../music_select/MusicSelectLampOrder.h"
#include "ChartRepositoryInternal.h"
#include "../BmsMetadataText.h"
#include "ChartMetaSql.h"
#include "ChartSqlExpressions.h"
#include "ChartStorageIdentity.h"
#include "../CanonicalDigest.h"
#include "../LongNoteModeUtils.h"
#include "../view/ClearLampColors.h"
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
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#if !defined(ASOBMASHOW_FOLDER_QUERY_ONLY)
namespace {
using asobmshow::chart_sql::chartArtworkOrderBy;
using asobmshow::chart_sql::chartFavoriteIndexedPredicate;
using asobmshow::chart_sql::chartSourceOrderBy;
using asobmshow::chart_sql::defaultChartMetaBeforeTargetPredicate;
using asobmshow::chart_sql::kChartMetaColumnCount;
using asobmshow::chart_sql::kChartMetaSelectColumns;
using asobmshow::chart_sql::matchedChartPathSubquery;
using asobmshow::chart_sql::normalizedSqlHash;
using asobmshow::chart_sql::preferredChartPredicate;
using asobmshow::chart_sql::sqlTextHasValue;

constexpr int kNoPlayClearMarkRank = -1;

void checkReadCancelled(std::stop_token stop) {
  if (stop.stop_requested()) throw std::runtime_error("chart read cancelled");
}

class ScopedReadCancellation {
public:
  ScopedReadCancellation(sqlite3 *database, std::stop_token stop)
      : database_(database), stop_(stop) {
    checkReadCancelled(stop_);
    if (stop_.stop_possible()) {
      sqlite3_progress_handler(database_, 256, [](void *context) {
        return static_cast<ScopedReadCancellation *>(context)
            ->stop_.stop_requested() ? 1 : 0;
      }, this);
    }
  }

  ~ScopedReadCancellation() {
    if (stop_.stop_possible()) sqlite3_progress_handler(database_, 0, nullptr, nullptr);
  }

private:
  sqlite3 *database_;
  std::stop_token stop_;
};

bool stepReadRow(sqlite3 *database, sqlite3_stmt *statement, std::stop_token stop) {
  checkReadCancelled(stop);
  const int status = sqlite3_step(statement);
  checkReadCancelled(stop);
  if (status != SQLITE_ROW && status != SQLITE_DONE && stop.stop_possible()) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  return status == SQLITE_ROW;
}

constexpr const char *kDifficultyEntrySelectColumns =
    "COALESCE(cm.path, ''),"
    "COALESCE(NULLIF(dte.md5, ''), cm.md5, ''),"
    "COALESCE(NULLIF(dte.sha256, ''), cm.sha256, ''),"
    "COALESCE(NULLIF(cm.title, ''), NULLIF(dte.title, ''), "
    "NULLIF(dte.sha256, ''), NULLIF(dte.md5, ''), 'Untitled'),"
    "COALESCE(NULLIF(cm.subtitle, ''), dte.subtitle, ''),"
    "COALESCE(cm.genre, ''),"
    "COALESCE(NULLIF(cm.artist, ''), dte.artist, ''),"
    "COALESCE(NULLIF(cm.sub_artist, ''), dte.subartist, ''),"
    "COALESCE(cm.folder, ''),"
    "COALESCE(cm.stage_file, ''),"
    "COALESCE(cm.banner, ''),"
    "COALESCE(cm.back_bmp, ''),"
    "COALESCE(cm.preview, ''),"
    "COALESCE(cm.level, 0),"
    "COALESCE(cm.difficulty, 0),"
    "COALESCE(cm.total, 100),"
    "COALESCE(cm.has_total, 0),"
    "COALESCE(cm.bpm, 0),"
    "COALESCE(cm.max_bpm, 0),"
    "COALESCE(cm.min_bpm, 0),"
    "COALESCE(cm.length, 0),"
    "COALESCE(cm.rank, 2),"
    "COALESCE(cm.player, 1),"
    "COALESCE(cm.keys, 5),"
    "COALESCE(cm.total_notes, 0),"
    "COALESCE(cm.total_long_notes, 0),"
    "COALESCE(cm.total_scratch_notes, 0),"
    "COALESCE(cm.total_backspin_notes, 0),"
    "COALESCE(cm.ln_mode, 0),"
    "COALESCE(cm.has_document, 0),"
    "COALESCE(cm.has_bpm_stop, 0),"
    "COALESCE(cm.has_scroll_change, 0),"
    "COALESCE(cm.add_date, 0),"
    "COALESCE(cm.total_landmine_notes, 0),"
    "COALESCE(cm.has_random_sequence, 0),"
    "COALESCE(cm.most_prevalent_bpm, 0),"
    "COALESCE(cm.has_bga, 0),"
    "COALESCE(cm.rank_type, 0),"
    "COALESCE(cm.total_is_relative, 0),"
    "COALESCE(cm.bmson_mode_hint, ''),"
    "dt.symbol || dte.level,"
    "CASE WHEN cm.path IS NULL THEN 1 ELSE 0 END";

constexpr const char *kDifficultyEntrySearchText =
    "rtrim(COALESCE(NULLIF(cm.title, ''), dte.title, '') || ' ' || "
    "COALESCE(NULLIF(cm.subtitle, ''), dte.subtitle, '') || ' ' || "
    "COALESCE(NULLIF(cm.artist, ''), dte.artist, '') || ' ' || "
    "COALESCE(NULLIF(cm.sub_artist, ''), dte.subartist, '') || ' ' || "
    "COALESCE(cm.genre, ''))";
constexpr const char *kDifficultyCourseEntrySelectColumns =
    "COALESCE(cm.path, ''),"
    "COALESCE(NULLIF(dce.md5, ''), NULLIF(dte.md5, ''), cm.md5, ''),"
    "COALESCE(NULLIF(dce.sha256, ''), NULLIF(dte.sha256, ''), cm.sha256, ''),"
    "COALESCE(NULLIF(cm.title, ''), NULLIF(dce.title, ''), "
    "NULLIF(dte.title, ''), NULLIF(dce.sha256, ''), NULLIF(dce.md5, ''), "
    "'Course chart ' || (dce.sort_order + 1)),"
    "COALESCE(NULLIF(cm.subtitle, ''), NULLIF(dce.subtitle, ''), "
    "dte.subtitle, ''),"
    "COALESCE(cm.genre, ''),"
    "COALESCE(NULLIF(cm.artist, ''), NULLIF(dce.artist, ''), dte.artist, ''),"
    "COALESCE(NULLIF(cm.sub_artist, ''), NULLIF(dce.subartist, ''), "
    "dte.subartist, ''),"
    "COALESCE(cm.folder, ''),"
    "COALESCE(cm.stage_file, ''),"
    "COALESCE(cm.banner, ''),"
    "COALESCE(cm.back_bmp, ''),"
    "COALESCE(cm.preview, ''),"
    "CASE WHEN cm.path IS NOT NULL THEN COALESCE(cm.level, 0) "
    "ELSE COALESCE(CAST(NULLIF(NULLIF(dce.level, ''), '0') AS REAL), "
    "CAST(NULLIF(dte.level, '') AS REAL), "
    "CAST(NULLIF(dce.level, '') AS REAL), 0) END,"
    "COALESCE(cm.difficulty, 0),"
    "COALESCE(cm.total, 100),"
    "COALESCE(cm.has_total, 0),"
    "COALESCE(cm.bpm, 0),"
    "COALESCE(cm.max_bpm, 0),"
    "COALESCE(cm.min_bpm, 0),"
    "COALESCE(cm.length, 0),"
    "COALESCE(cm.rank, 2),"
    "COALESCE(cm.player, 1),"
    "COALESCE(cm.keys, 5),"
    "COALESCE(cm.total_notes, 0),"
    "COALESCE(cm.total_long_notes, 0),"
    "COALESCE(cm.total_scratch_notes, 0),"
    "COALESCE(cm.total_backspin_notes, 0),"
    "COALESCE(cm.ln_mode, 0),"
    "COALESCE(cm.has_document, 0),"
    "COALESCE(cm.has_bpm_stop, 0),"
    "COALESCE(cm.has_scroll_change, 0),"
    "COALESCE(cm.add_date, 0),"
    "COALESCE(cm.total_landmine_notes, 0),"
    "COALESCE(cm.has_random_sequence, 0),"
    "COALESCE(cm.most_prevalent_bpm, 0),"
    "COALESCE(cm.has_bga, 0),"
    "COALESCE(cm.rank_type, 0),"
    "COALESCE(cm.total_is_relative, 0),"
    "COALESCE(cm.bmson_mode_hint, ''),"
    "COALESCE(NULLIF(dt.symbol || NULLIF(NULLIF(dce.level, ''), '0'), "
    "dt.symbol), NULLIF(dt.symbol || NULLIF(dte.level, ''), dt.symbol), "
    "NULLIF(dt.symbol || NULLIF(dce.level, ''), dt.symbol), "
    "NULLIF(dt.symbol || NULLIF(dc.level, ''), dt.symbol), ''),"
    "CASE WHEN cm.path IS NULL THEN 1 ELSE 0 END";
constexpr const char *kDifficultyCourseEntrySearchText =
    "rtrim(COALESCE(NULLIF(cm.title, ''), NULLIF(dce.title, ''), "
    "dte.title, '') || ' ' || "
    "COALESCE(NULLIF(cm.subtitle, ''), NULLIF(dce.subtitle, ''), "
    "dte.subtitle, '') || ' ' || "
    "COALESCE(NULLIF(cm.artist, ''), NULLIF(dce.artist, ''), "
    "dte.artist, '') || ' ' || "
    "COALESCE(NULLIF(cm.sub_artist, ''), NULLIF(dce.subartist, ''), "
    "dte.subartist, '') || ' ' || "
    "COALESCE(cm.genre, '') || ' ' || dc.name || ' ' || dc.group_name)";
constexpr const char *kSolidArchiveSelectColumns =
    "sa.path, sa.name, sa.archive_size, sa.uncompressed_size, sa.file_count";

std::atomic<std::uint64_t> gLibraryRevision{1};
std::mutex gLibraryChangesMutex;
std::map<std::filesystem::path, std::uint64_t> gLibraryChangedRoots;
std::uint64_t gLibraryUnknownRevision = 1;
constexpr std::size_t kLibraryChangeRootLimit = 4096;

std::string columnString(sqlite3_stmt *stmt, int idx);

void bumpLibraryRevision(const std::vector<std::filesystem::path> &roots = {}) {
  std::lock_guard lock(gLibraryChangesMutex);
  const auto revision = gLibraryRevision.load(std::memory_order_relaxed) + 1;
  bool unknown = roots.empty();
  for (auto root : roots) {
    if (root.empty()) { unknown = true; break; }
    chart_storage_identity::ToAbsolutePath(root);
    gLibraryChangedRoots[root.lexically_normal()] = revision;
    if (gLibraryChangedRoots.size() > kLibraryChangeRootLimit) { unknown = true; break; }
  }
  if (unknown) {
    gLibraryChangedRoots.clear();
    gLibraryUnknownRevision = revision;
  }
  gLibraryRevision.store(revision, std::memory_order_release);
}

using asobmshow::bms_metadata::lowerCopy;
using asobmshow::bms_metadata::normalizedHash;
using asobmshow::bms_metadata::trimCopy;

std::string sqlColumn(std::string_view alias, std::string_view column) {
  return std::string(alias) + "." + std::string(column);
}

std::string storedHashColumn(std::string_view alias, std::string_view column) {
  return sqlColumn(alias, column);
}

std::string sqlHashColumnHasValue(std::string_view alias,
                                  std::string_view column) {
  return sqlColumn(alias, column) + " != ''";
}

std::string chartFavoriteIdentityKey(const char *favoriteAlias);

std::string chartFavoriteChartCandidateBranch(const std::string &matchCondition,
                                              int identityRank) {
  std::string query = "SELECT cm.*, cf.added_at AS favorite_added_at, ";
  query += chartFavoriteIdentityKey("cf");
  query += " AS favorite_identity_key, ";
  query += std::to_string(identityRank);
  query += " AS identity_rank FROM chart_favorites cf JOIN chart_meta cm ON ";
  query += matchCondition;
  return query;
}

std::string chartFavoriteChartCandidateQuery() {
  const std::string prefix(asobmshow::chart_sql::kStoredDocumentsBmsPrefix);
  const std::string favoriteSha256 = "cf.chart_sha256";
  const std::string favoriteMd5 = "cf.chart_md5";
  const std::string favoritePath = "cf.chart_path";
  const std::string shaMatch =
      favoriteSha256 + " != '' AND cm.sha256 = " + favoriteSha256;
  const std::string md5Match =
      favoriteMd5 + " != '' AND cm.md5 = " + favoriteMd5;
  const std::string nonHashMatch =
      "NOT (" + shaMatch + ") AND NOT (" + md5Match + ")";

  std::vector<std::string> branches;
  branches.push_back(chartFavoriteChartCandidateBranch(shaMatch, 0));
  branches.push_back(chartFavoriteChartCandidateBranch(
      md5Match + " AND NOT (" + shaMatch + ")", 1));
  branches.push_back(chartFavoriteChartCandidateBranch(
      favoritePath + " != '' AND cm.path = " + favoritePath + " AND " +
          nonHashMatch,
      2));
  branches.push_back(chartFavoriteChartCandidateBranch(
      favoritePath + " != '' AND cm.path = '" + prefix + "' || " +
          favoritePath + " AND " + nonHashMatch,
      2));
  branches.push_back(chartFavoriteChartCandidateBranch(
      favoritePath + " LIKE '" + prefix + "%' AND cm.path = substr(" +
          favoritePath + ", length('" + prefix + "') + 1) AND " +
          nonHashMatch,
      2));

  std::string query;
  for (std::size_t i = 0; i < branches.size(); ++i) {
    if (i > 0) {
      query += " UNION ALL ";
    }
    query += branches[i];
  }
  return query;
}

std::string chartFavoriteColumnExpr(const char *chartAlias) {
  return "CASE WHEN " + chartFavoriteIndexedPredicate(chartAlias) +
         " THEN 1 ELSE 0 END";
}

std::string songReviewFavoriteColumnExpr(const char *chartAlias) {
  const std::string alias(chartAlias);
  return "COALESCE((SELECT sr.favorite FROM review sr WHERE sr.sha256 = " +
         alias + ".sha256), 0)";
}

std::string chartFavoriteIdentityKey(const char *favoriteAlias) {
  const std::string alias(favoriteAlias);
  return "COALESCE(NULLIF(" + alias + ".chart_sha256, ''), NULLIF(" + alias +
         ".chart_md5, ''), " + alias + ".chart_path)";
}

struct ChartFavoriteIdentity {
  std::string chartPath;
  std::string sha256;
  std::string md5;
};

ChartFavoriteIdentity chartFavoriteIdentityFor(
    const bms_parser::ChartMeta &chartMeta) {
  return {
      .chartPath = chart_storage_identity::StoredPathText(chartMeta.BmsPath),
      .sha256 = normalizedHash(chartMeta.SHA256),
      .md5 = normalizedHash(chartMeta.MD5),
  };
}

std::string chartFavoriteDeletePredicate() {
  return "chart_path = ?1 OR (?2 != '' AND chart_sha256 = ?2) "
         "OR (?3 != '' AND chart_md5 = ?3)";
}

void bindChartFavoriteDeleteIdentity(sqlite3_stmt *stmt,
                                     const ChartFavoriteIdentity &identity) {
  bindSqliteText(stmt, 1, identity.chartPath);
  bindSqliteText(stmt, 2, identity.sha256);
  bindSqliteText(stmt, 3, identity.md5);
}

void logSqlErrorText(const char *context, const std::string &error);
void logSqlError(const char *context, sqlite3 *db);

bool updateSongReviewChartFavorite(sqlite3 *db, std::string_view sha256,
                                   bool favorite, bool &changed) {
  changed = false;
  // SongReviewAccessor only persists a review when SongData supplies a
  // non-empty SHA-256.  Keep a path-only Aso library favourite usable by its
  // existing UI, but do not manufacture a review identity for it.
  if (sha256.empty()) {
    return true;
  }

  const char *query =
      favorite
          ? "INSERT INTO review(sha256, favorite) VALUES(?1, 2) "
            "ON CONFLICT(sha256) DO UPDATE SET "
            "favorite = review.favorite | excluded.favorite"
          : "UPDATE review SET favorite = favorite & ~2 WHERE sha256 = ?1";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "preparing SongReview chart favorite",
                                    logSqlErrorText) ||
      !bindSqliteText(stmt.get(), 1, std::string(sha256))) {
    return false;
  }
  if (sqlite3_step(stmt.get()) != SQLITE_DONE) {
    logSqlError("updating SongReview chart favorite", db);
    return false;
  }
  changed = sqlite3_changes(db) > 0;
  return true;
}

void logSqlErrorText(const char *context, const std::string &error) {
  std::cerr << "SQL error while " << context << ": " << error << "\n";
}

void logSqlError(const char *context, sqlite3 *db) {
  logSqlErrorText(context, sqliteDatabaseError(db));
}
std::string scoreLongNoteModeExpr(const std::string &alias,
                                  int selectedLongNoteMode) {
  const std::string selected =
      std::to_string(
          long_note_mode::normalizeSelectedValue(selectedLongNoteMode));
  const std::string lnModeExpr = "COALESCE(" + alias + ".ln_mode, 0)";
  return "(CASE WHEN COALESCE(" + alias + ".total_long_notes, 0) + COALESCE(" +
         alias + ".total_backspin_notes, 0) <= 0 THEN 0 "
         "WHEN " +
         long_note_mode::sqlValidValuePredicate(lnModeExpr) + " THEN " +
         alias + ".ln_mode ELSE " + selected + " END)";
}

std::string scoreRankLookupExpr(const std::string &sha256Expr,
                                const std::string &lnModeExpr) {
  return score_cache_queries::scoreRankLookupExpr(sha256Expr, lnModeExpr);
}

std::string scoreBestLookupExpr(const std::string &sha256Expr,
                                const std::string &lnModeExpr,
                                const std::string &column) {
  return score_cache_queries::scoreBestLookupExpr(sha256Expr, lnModeExpr,
                                                  column);
}

std::string scoreRankOrderExpr(const std::string &scoreRankExpr) {
  return "(CASE " + scoreRankExpr +
         " WHEN 'MAX' THEN 9"
         " WHEN 'MAX -' THEN 8"
         " WHEN 'AAA' THEN 7"
         " WHEN 'AA' THEN 6"
         " WHEN 'A' THEN 5"
         " WHEN 'B' THEN 4"
         " WHEN 'C' THEN 3"
         " WHEN 'D' THEN 2"
         " WHEN 'E' THEN 1"
         " WHEN 'F' THEN 0"
         " ELSE NULL END)";
}

std::string chartClearMarkRankExpr(const std::string &alias,
                                   int selectedLongNoteMode) {
  const std::string lnModeExpr =
      scoreLongNoteModeExpr(alias, selectedLongNoteMode);
  return "COALESCE(" +
         scoreRankLookupExpr(storedHashColumn(alias, "sha256"), lnModeExpr) +
         ", " +
         std::to_string(kNoPlayClearMarkRank) + ")";
}

std::string chartClearMarkPredicate(const std::string &alias,
                                    const ChartMetaQuery &chartQuery) {
  std::string comparison = " = ";
  if (chartQuery.clearMarkOrAbove) {
    comparison = " >= ";
  } else if (chartQuery.clearMarkOrBelow) {
    comparison = " <= ";
  }
  return chartClearMarkRankExpr(alias, chartQuery.selectedLongNoteMode) +
         comparison + clearLampOrderSql("@clear_mark_rank");
}

std::string difficultyEntryClearMarkRankExpr(
    const std::string &entryAlias, const std::string &chartAlias,
    int selectedLongNoteMode) {
  const std::string lnModeExpr =
      scoreLongNoteModeExpr(chartAlias, selectedLongNoteMode);
  return "COALESCE(" +
         scoreRankLookupExpr(storedHashColumn(entryAlias, "sha256"),
                             lnModeExpr) +
         ", " +
         scoreRankLookupExpr(storedHashColumn(chartAlias, "sha256"),
                             lnModeExpr) +
         ", " + std::to_string(kNoPlayClearMarkRank) + ")";
}

std::string difficultyEntryClearMarkPredicate(const std::string &entryAlias,
                                             const std::string &chartAlias,
                                             const ChartMetaQuery &chartQuery) {
  std::string comparison = " = ";
  if (chartQuery.clearMarkOrAbove) {
    comparison = " >= ";
  } else if (chartQuery.clearMarkOrBelow) {
    comparison = " <= ";
  }
  return difficultyEntryClearMarkRankExpr(entryAlias, chartAlias,
                                          chartQuery.selectedLongNoteMode) +
         comparison + clearLampOrderSql("@clear_mark_rank");
}

std::string chartBestScoreExpr(const std::string &alias,
                               const std::string &column,
                               int selectedLongNoteMode) {
  const std::string lnModeExpr =
      scoreLongNoteModeExpr(alias, selectedLongNoteMode);
  return scoreBestLookupExpr(storedHashColumn(alias, "sha256"), lnModeExpr,
                             column);
}

std::string difficultyEntryBestScoreExpr(const std::string &entryAlias,
                                         const std::string &chartAlias,
                                         const std::string &column,
                                         int selectedLongNoteMode) {
  const std::string lnModeExpr =
      scoreLongNoteModeExpr(chartAlias, selectedLongNoteMode);
  return "COALESCE(" +
         scoreBestLookupExpr(storedHashColumn(entryAlias, "sha256"),
                             lnModeExpr, column) +
         ", " +
         scoreBestLookupExpr(storedHashColumn(chartAlias, "sha256"),
                             lnModeExpr, column) +
         ")";
}

// Use the same maximum as the displayed EX rate, including legacy records.
std::string scoreRateExpr(const std::string &score, const std::string &maxScore,
                          const std::string &chartAlias) {
  return "(1.0 * " + score + " / COALESCE(NULLIF(MAX(" + maxScore +
         ", 0), 0), CASE WHEN " + chartAlias + ".total_notes > 0 THEN " +
         chartAlias + ".total_notes * 2.0 END))";
}

std::string effectiveMinBpmExpr(const std::string &alias) {
  return "(CASE WHEN COALESCE(" + alias +
         ".min_bpm, 0) > 0 THEN " + alias +
         ".min_bpm WHEN COALESCE(" + alias + ".max_bpm, 0) > 0 THEN " +
         alias + ".max_bpm ELSE COALESCE(" + alias + ".bpm, 0) END)";
}

std::string effectiveMaxBpmExpr(const std::string &alias) {
  return "(CASE WHEN COALESCE(" + alias +
         ".max_bpm, 0) > 0 THEN " + alias +
         ".max_bpm WHEN COALESCE(" + alias + ".min_bpm, 0) > 0 THEN " +
         alias + ".min_bpm ELSE COALESCE(" + alias + ".bpm, 0) END)";
}

std::string mainBpmExpr(const std::string &alias) {
  return "COALESCE(" + alias + ".bpm, 0)";
}

bool chartMetaQueryHasCourseFilter(const ChartMetaQuery &chartQuery) {
  return chartQuery.coursesOnly || chartQuery.courseId > 0 ||
         chartQuery.courseTableId > 0 || chartQuery.courseGroupName.has_value();
}

bool chartMetaQueryUsesDifficultyEntries(const ChartMetaQuery &chartQuery) {
  return !chartQuery.rawSongData && chartQuery.tableId > 0 &&
         !chartQuery.coursesOnly &&
         chartQuery.courseId <= 0 && chartQuery.courseTableId <= 0 &&
         !chartQuery.courseGroupName.has_value();
}

bool chartMetaQueryUsesCourseEntries(const ChartMetaQuery &chartQuery) {
  return chartQuery.coursesOnly || chartQuery.courseId > 0 ||
         chartQuery.courseTableId > 0 || chartQuery.courseGroupName.has_value();
}

bool chartMetaQueryHasBpmFilter(const ChartMetaQuery &chartQuery) {
  return chartQuery.bpmMin.has_value() || chartQuery.bpmMax.has_value();
}

bool chartMetaQueryHasScoreFilter(const ChartMetaQuery &chartQuery) {
  return chartQuery.scoreRank.has_value();
}

bool chartMetaQueryNeedsBestScore(const ChartMetaQuery &chartQuery) {
  return chartMetaQueryHasScoreFilter(chartQuery) ||
         chartQuery.sortCriterion == ChartRecordSortCriterion::Rate;
}

bool chartMetaQueryNeedsScoreCache(const ChartMetaQuery &chartQuery) {
  return chartQuery.clearMarkFilter || chartMetaQueryHasScoreFilter(chartQuery) ||
         chartQuery.sortCriterion == ChartRecordSortCriterion::ClearMark ||
         chartQuery.sortCriterion == ChartRecordSortCriterion::Rate;
}

bool chartMetaQueryNeedsChartJoinForDifficultyEntries(
    const ChartMetaQuery &chartQuery) {
  return chartQuery.allowedSha256.has_value() || !chartQuery.keyword.empty() ||
         chartQuery.clearMarkFilter ||
         chartQuery.keyMode.has_value() ||
         chartQuery.exactFolder.has_value() ||
         chartQuery.parentFolder.has_value() ||
         chartQuery.recursiveFolder.has_value() ||
         chartMetaQueryHasBpmFilter(chartQuery) ||
         chartMetaQueryHasScoreFilter(chartQuery) ||
         chartMetaQueryNeedsBestScore(chartQuery);
}

bool chartMetaQueryNeedsChartJoinForCourseEntries(
    const ChartMetaQuery &chartQuery) {
  return chartQuery.allowedSha256.has_value() || !chartQuery.keyword.empty() ||
         chartQuery.clearMarkFilter ||
         chartQuery.keyMode.has_value() ||
         chartQuery.exactFolder.has_value() ||
         chartQuery.parentFolder.has_value() ||
         chartQuery.recursiveFolder.has_value() ||
         chartMetaQueryHasBpmFilter(chartQuery) ||
         chartMetaQueryHasScoreFilter(chartQuery) ||
         chartMetaQueryNeedsBestScore(chartQuery);
}

void appendExactFolderFilter(std::string &query, const std::string &chartAlias,
                             const ChartMetaQuery &chartQuery,
                             bool matchExactFolderSeparators = false) {
  if (chartQuery.recursiveFolder.has_value()) {
    const std::string folder = chartAlias + ".folder";
    const std::string windowsRoot = "replace(@recursive_folder, '/', '\\')";
    const std::string prefix = "(@recursive_folder || '/')";
    const std::string pathMatches =
        "substr(replace(" + chartAlias + ".path, '\\', '/'), 1, length(" +
        prefix + ")) = " + prefix;
    query += " AND (" + folder +
             " = @recursive_folder AND @recursive_folder <> '' OR (" + folder +
             " >= " + prefix + " AND " + folder +
             " < (@recursive_folder || '0')) OR " + folder + " = " +
             windowsRoot + " AND @recursive_folder <> '' OR (" + folder +
             " >= (" + windowsRoot +
             " || '\\') AND " + folder + " < (" + windowsRoot +
             " || ']')) OR (" + folder + " = '' AND " + pathMatches +
             ") OR (" + folder + " IS NULL AND " + pathMatches + "))";
  }
  if (chartQuery.parentFolder.has_value()) {
    const std::string folder = chartAlias + ".folder";
    const std::string prefix = "(@parent_folder || '/')";
    const std::string windowsParent = "replace(@parent_folder, '/', '\\')";
    const std::string windowsPrefix = "(" + windowsParent + " || '\\')";
    const std::string remainder =
        "substr(replace(" + chartAlias + ".path, '\\', '/'), length(" +
        prefix + ") + 1)";
    const std::string pathParentMatches =
        "substr(replace(" + chartAlias + ".path, '\\', '/'), 1, length(" +
        prefix + ")) = " + prefix + " AND instr(" + remainder +
        ", '/') > 0 AND instr(substr(" + remainder + ", instr(" +
        remainder + ", '/') + 1), '/') = 0";
    query += " AND ((" + folder + " >= " + prefix + " AND " + folder +
             " < (@parent_folder || '0') AND instr(substr(" + folder +
             ", length(" + prefix + ") + 1), '/') = 0) OR (" + folder +
             " >= " + windowsPrefix + " AND " + folder + " < (" +
             windowsParent + " || ']') AND instr(substr(" + folder +
             ", length(" + windowsPrefix + ") + 1), '\\') = 0 AND "
             "instr(substr(" + folder + ", length(" + windowsPrefix +
             ") + 1), '/') = 0) OR (" + folder + " = '' AND " +
             pathParentMatches + ") OR (" + folder + " IS NULL AND " +
             pathParentMatches + "))";
  }
  if (chartQuery.exactFolder.has_value()) {
    const std::string normalizedPath =
        "replace(" + chartAlias + ".path, '\\', '/')";
    const auto folderPrefix =
        "(rtrim(replace(@exact_folder, '\\', '/'), '/') || '/')";
    const std::string pathParentMatches =
        "substr(" + normalizedPath + ", 1, length(" + folderPrefix + ")) = " +
        folderPrefix + " AND instr(substr(" + normalizedPath + ", length(" +
        folderPrefix + ") + 1), '/') = 0";
    query += " AND (" + chartAlias + ".folder = @exact_folder";
    if (matchExactFolderSeparators) {
      const std::string normalizedFolder =
          "rtrim(replace(@exact_folder, '\\', '/'), '/')";
      query += " OR " + chartAlias + ".folder = " + normalizedFolder +
               " AND " + normalizedFolder + " <> '' OR " + chartAlias +
               ".folder = replace(" + normalizedFolder + ", '/', '\\') AND " +
               normalizedFolder + " <> ''";
    }
    query += " OR (" + chartAlias + ".folder = '' AND " + pathParentMatches + ") OR (" +
             chartAlias + ".folder IS NULL AND " + pathParentMatches + "))";
  }
}

void bindExactFolderFilter(sqlite3_stmt *stmt, int &bindIndex,
                           const ChartMetaQuery &chartQuery) {
  if (chartQuery.recursiveFolder.has_value()) {
    auto root = chart_storage_identity::StoredFolderPathText(
        *chartQuery.recursiveFolder);
    std::ranges::replace(root, '\\', '/');
    while (!root.empty() && root.back() == '/') root.pop_back();
    bindSqliteText(stmt, bindIndex++, root);
  }
  if (chartQuery.parentFolder.has_value()) {
    auto parent =
        chart_storage_identity::StoredFolderPathText(*chartQuery.parentFolder);
    std::ranges::replace(parent, '\\', '/');
    while (!parent.empty() && parent.back() == '/') parent.pop_back();
    bindSqliteText(stmt, bindIndex++, parent);
  }
  if (chartQuery.exactFolder.has_value()) {
    bindSqliteText(
        stmt, bindIndex++,
        chart_storage_identity::StoredFolderPathText(*chartQuery.exactFolder));
  }
}

void appendChartMetadataFilters(std::string &query, const std::string &chartAlias,
                                 const ChartMetaQuery &chartQuery) {
  if (chartQuery.keyMode.has_value()) {
    query += " AND " + chartAlias + ".keys = @key_mode";
    const int mode = *chartQuery.keyMode;
    if (mode == 5 || mode == 7 || mode == -5 || mode == -7) {
      // Match the library's labels without parsing chart payloads. Long scratches
      // count as scratches even when there are no ordinary scratch notes.
      query += mode < 0 ? " AND NOT (" : " AND (";
      query += "COALESCE(" + chartAlias + ".total_scratch_notes,0) > 0 OR COALESCE(" +
               chartAlias + ".total_backspin_notes,0) > 0)";
    }
  }
  if (!chartMetaQueryHasBpmFilter(chartQuery)) {
    return;
  }
  query += " AND " + chartAlias + ".path IS NOT NULL";
  if (chartQuery.bpmMin.has_value()) {
    query += " AND " + effectiveMaxBpmExpr(chartAlias) + " >= @bpm_min";
  }
  if (chartQuery.bpmMax.has_value()) {
    query += " AND " + effectiveMinBpmExpr(chartAlias) + " <= @bpm_max";
  }
}

void appendDifficultyLevelRangeFilter(std::string &query,
                                      const ChartMetaQuery &chartQuery) {
  if (!chartQuery.difficultyMinLevel.has_value() &&
      !chartQuery.difficultyMaxLevel.has_value()) {
    return;
  }
  query +=
      " AND dte.level IN (SELECT dl.level FROM ("
      "SELECT level, MIN(sort_order) AS level_sort "
      "FROM difficulty_table_entries WHERE table_id = @table_id "
      "GROUP BY level) dl WHERE 1 = 1";
  if (chartQuery.difficultyMinLevel.has_value()) {
    query +=
        " AND dl.level_sort >= (SELECT MIN(dte_min.sort_order) "
        "FROM difficulty_table_entries dte_min WHERE "
        "dte_min.table_id = @table_id AND dte_min.level = "
        "@difficulty_min_level)";
  }
  if (chartQuery.difficultyMaxLevel.has_value()) {
    query +=
        " AND dl.level_sort <= (SELECT MIN(dte_max.sort_order) "
        "FROM difficulty_table_entries dte_max WHERE "
        "dte_max.table_id = @table_id AND dte_max.level = "
        "@difficulty_max_level)";
  }
  query += ")";
}

void appendChartScoreRankFilter(std::string &query,
                                const std::string &chartAlias,
                                const ChartMetaQuery &chartQuery) {
  if (!chartQuery.scoreRank.has_value()) {
    return;
  }
  const std::string scoreRankExpr =
      chartBestScoreExpr(chartAlias, "score_rank",
                         chartQuery.selectedLongNoteMode);
  query += " AND ";
  if (chartQuery.scoreRankOrAbove) {
    query += scoreRankOrderExpr(scoreRankExpr) + " >= " +
             scoreRankOrderExpr("@score_rank");
  } else if (chartQuery.scoreRankOrBelow) {
    query += scoreRankOrderExpr(scoreRankExpr) + " <= " +
             scoreRankOrderExpr("@score_rank");
  } else {
    query += scoreRankExpr + " = @score_rank";
  }
}

void appendDifficultyEntryScoreRankFilter(std::string &query,
                                          const std::string &entryAlias,
                                          const std::string &chartAlias,
                                          const ChartMetaQuery &chartQuery) {
  if (!chartQuery.scoreRank.has_value()) {
    return;
  }
  const std::string scoreRankExpr =
      difficultyEntryBestScoreExpr(entryAlias, chartAlias, "score_rank",
                                   chartQuery.selectedLongNoteMode);
  query += " AND ";
  if (chartQuery.scoreRankOrAbove) {
    query += scoreRankOrderExpr(scoreRankExpr) + " >= " +
             scoreRankOrderExpr("@score_rank");
  } else if (chartQuery.scoreRankOrBelow) {
    query += scoreRankOrderExpr(scoreRankExpr) + " <= " +
             scoreRankOrderExpr("@score_rank");
  } else {
    query += scoreRankExpr + " = @score_rank";
  }
}

void bindCommonChartFilterParameters(sqlite3_stmt *stmt, int &bindIndex,
                                     const ChartMetaQuery &chartQuery) {
  if (chartQuery.keyMode.has_value()) {
    const int mode = *chartQuery.keyMode;
    sqlite3_bind_int(stmt, bindIndex++, mode == -5 || mode == -7 ? -mode : mode);
  }
  if (chartQuery.bpmMin.has_value()) {
    sqlite3_bind_double(stmt, bindIndex++, *chartQuery.bpmMin);
  }
  if (chartQuery.bpmMax.has_value()) {
    sqlite3_bind_double(stmt, bindIndex++, *chartQuery.bpmMax);
  }
  if (chartQuery.scoreRank.has_value()) {
    bindSqliteText(stmt, bindIndex++, *chartQuery.scoreRank);
  }
}

std::string sortDirectionSql(ChartRecordSortDirection direction) {
  return direction == ChartRecordSortDirection::Ascending ? "ASC" : "DESC";
}

void appendNullableOrderExpr(std::string &query, const std::string &expr,
                             ChartRecordSortDirection direction) {
  query += expr;
  query += " IS NULL, ";
  query += expr;
  query += " ";
  query += sortDirectionSql(direction);
}

std::string difficultyLevelSortExpr(const std::string &entryAlias) {
  return "(SELECT MIN(dte_level.sort_order) FROM difficulty_table_entries "
         "dte_level WHERE dte_level.table_id = " +
         entryAlias + ".table_id AND dte_level.level = " + entryAlias +
         ".level)";
}

void appendChartMetaOrderBy(std::string &query,
                            const ChartMetaQuery &chartQuery,
                            const std::string &chartAlias) {
  query += " ORDER BY ";
  const auto direction = chartQuery.sortDirection;
  switch (chartQuery.sortCriterion) {
  case ChartRecordSortCriterion::ClearMark:
    query += chartClearMarkRankExpr(chartAlias, chartQuery.selectedLongNoteMode);
    query += " ";
    query += sortDirectionSql(direction);
    query += ", ";
    appendNullableOrderExpr(
        query,
        chartBestScoreExpr(chartAlias, "score",
                           chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    appendNullableOrderExpr(
        query,
        chartBestScoreExpr(chartAlias, "max_combo",
                           chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    break;
  case ChartRecordSortCriterion::Rate:
    appendNullableOrderExpr(
        query,
        scoreRateExpr(
            chartBestScoreExpr(chartAlias, "score", chartQuery.selectedLongNoteMode),
            chartBestScoreExpr(chartAlias, "max_score", chartQuery.selectedLongNoteMode),
            chartAlias),
        direction);
    query += ", ";
    query += chartClearMarkRankExpr(chartAlias, chartQuery.selectedLongNoteMode);
    query += " DESC, ";
    appendNullableOrderExpr(
        query,
        chartBestScoreExpr(chartAlias, "max_combo",
                           chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    break;
  case ChartRecordSortCriterion::Title:
    query += chartAlias + ".title COLLATE NOCASE " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MinBpm:
    query += effectiveMinBpmExpr(chartAlias) + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MaxBpm:
    query += effectiveMaxBpmExpr(chartAlias) + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MainBpm:
    query += mainBpmExpr(chartAlias) + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::Difficulty:
    query += chartAlias + ".level " + sortDirectionSql(direction) + ", ";
    break;
  case ChartRecordSortCriterion::Default:
    break;
  }
  query += chartAlias + ".title COLLATE NOCASE, " + chartAlias + ".path";
}

void appendDifficultyEntryOrderBy(std::string &query,
                                  const ChartMetaQuery &chartQuery) {
  const std::string missingExpr = "CASE WHEN cm.path IS NULL THEN 1 ELSE 0 END";
  const std::string titleExpr =
      "COALESCE(NULLIF(cm.title, ''), dte.title, '')";
  query += " ORDER BY " + missingExpr + ", ";
  const auto direction = chartQuery.sortDirection;
  switch (chartQuery.sortCriterion) {
  case ChartRecordSortCriterion::ClearMark:
    query += difficultyEntryClearMarkRankExpr(
        "dte", "cm", chartQuery.selectedLongNoteMode);
    query += " ";
    query += sortDirectionSql(direction);
    query += ", ";
    appendNullableOrderExpr(
        query,
        difficultyEntryBestScoreExpr("dte", "cm", "score",
                                     chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    appendNullableOrderExpr(
        query,
        difficultyEntryBestScoreExpr("dte", "cm", "max_combo",
                                     chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    break;
  case ChartRecordSortCriterion::Rate:
    appendNullableOrderExpr(
        query,
        scoreRateExpr(
            difficultyEntryBestScoreExpr("dte", "cm", "score",
                                         chartQuery.selectedLongNoteMode),
            difficultyEntryBestScoreExpr("dte", "cm", "max_score",
                                         chartQuery.selectedLongNoteMode),
            "cm"),
        direction);
    query += ", ";
    query += difficultyEntryClearMarkRankExpr(
        "dte", "cm", chartQuery.selectedLongNoteMode);
    query += " DESC, ";
    appendNullableOrderExpr(
        query,
        difficultyEntryBestScoreExpr("dte", "cm", "max_combo",
                                     chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    break;
  case ChartRecordSortCriterion::Title:
    query += titleExpr + " COLLATE NOCASE " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MinBpm:
    query += effectiveMinBpmExpr("cm") + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MaxBpm:
    query += effectiveMaxBpmExpr("cm") + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MainBpm:
    query += mainBpmExpr("cm") + " " + sortDirectionSql(direction) + ", ";
    break;
  case ChartRecordSortCriterion::Difficulty:
    query += difficultyLevelSortExpr("dte") + " " +
             sortDirectionSql(direction) + ", ";
    break;
  case ChartRecordSortCriterion::Default:
    break;
  }
  query += "dte.sort_order, " + titleExpr + " COLLATE NOCASE, dte.id";
}

void appendDifficultyCourseEntryOrderBy(std::string &query,
                                        const ChartMetaQuery &chartQuery) {
  const std::string titleExpr =
      "COALESCE(NULLIF(cm.title, ''), dce.title, '')";
  query += " ORDER BY ";
  const auto direction = chartQuery.sortDirection;
  switch (chartQuery.sortCriterion) {
  case ChartRecordSortCriterion::ClearMark:
    query += difficultyEntryClearMarkRankExpr(
        "dce", "cm", chartQuery.selectedLongNoteMode);
    query += " ";
    query += sortDirectionSql(direction);
    query += ", ";
    appendNullableOrderExpr(
        query,
        difficultyEntryBestScoreExpr("dce", "cm", "score",
                                     chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    appendNullableOrderExpr(
        query,
        difficultyEntryBestScoreExpr("dce", "cm", "max_combo",
                                     chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    break;
  case ChartRecordSortCriterion::Rate:
    appendNullableOrderExpr(
        query,
        scoreRateExpr(
            difficultyEntryBestScoreExpr("dce", "cm", "score",
                                         chartQuery.selectedLongNoteMode),
            difficultyEntryBestScoreExpr("dce", "cm", "max_score",
                                         chartQuery.selectedLongNoteMode),
            "cm"),
        direction);
    query += ", ";
    query += difficultyEntryClearMarkRankExpr(
        "dce", "cm", chartQuery.selectedLongNoteMode);
    query += " DESC, ";
    appendNullableOrderExpr(
        query,
        difficultyEntryBestScoreExpr("dce", "cm", "max_combo",
                                     chartQuery.selectedLongNoteMode),
        ChartRecordSortDirection::Descending);
    query += ", ";
    break;
  case ChartRecordSortCriterion::Title:
    query += titleExpr + " COLLATE NOCASE " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MinBpm:
    query += effectiveMinBpmExpr("cm") + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MaxBpm:
    query += effectiveMaxBpmExpr("cm") + " " + sortDirectionSql(direction) +
             ", ";
    break;
  case ChartRecordSortCriterion::MainBpm:
    query += mainBpmExpr("cm") + " " + sortDirectionSql(direction) + ", ";
    break;
  case ChartRecordSortCriterion::Difficulty:
  case ChartRecordSortCriterion::Default:
    break;
  }
  query += "dc.sort_order, dce.sort_order, " + titleExpr +
           " COLLATE NOCASE, dce.id";
}

std::string matchedDifficultyEntryIdSubquery(
    const std::string &courseEntryAlias = "dce",
    const std::string &courseAlias = "dc",
    const std::string &matchAlias = "dte_match") {
  // An OR plus ORDER BY lets SQLite scan the table's sort-order index for
  // every course stage. Collect candidates through both hash indexes first,
  // then preserve the authored ordering across their union.
  const auto candidates = [&](std::string_view hash) {
    return "SELECT " + matchAlias + ".id, " + matchAlias + ".sort_order, " +
           matchAlias + ".title FROM difficulty_table_entries " + matchAlias +
           " WHERE " + matchAlias + ".table_id = " + courseAlias +
           ".table_id AND " + sqlHashColumnHasValue(courseEntryAlias, hash) +
           " AND " + storedHashColumn(matchAlias, hash) + " = " +
           storedHashColumn(courseEntryAlias, hash);
  };
  return "(SELECT id FROM (" + candidates("sha256") + " UNION " +
         candidates("md5") +
         ") ORDER BY sort_order, title COLLATE NOCASE LIMIT 1)";
}

void appendKeywordFilter(std::string &query, const std::string &alias,
                         const std::string &keyword) {
  if (!keyword.empty()) {
    query += " AND rtrim(" + alias + ".title || ' ' || " + alias +
             ".subtitle || ' ' || " + alias + ".artist || ' ' || " + alias +
             ".sub_artist || ' ' || " + alias + ".genre) LIKE @text";
  }
}

void appendAllowedChartHashes(std::string &query, const ChartMetaQuery &chartQuery) {
  if (chartQuery.allowedSha256)
    query += " AND cm.sha256 IN (SELECT value FROM json_each(@allowed_sha256))";
}

void bindAllowedChartHashes(sqlite3_stmt *stmt, int &bindIndex,
                            const ChartMetaQuery &chartQuery) {
  if (chartQuery.allowedSha256)
    bindSqliteText(stmt, bindIndex++, nlohmann::json(*chartQuery.allowedSha256).dump());
}

void appendChartMetaFilters(std::string &query,
                            const ChartMetaQuery &chartQuery) {
  appendKeywordFilter(query, "cm", chartQuery.keyword);

  appendExactFolderFilter(query, "cm", chartQuery);
  appendAllowedChartHashes(query, chartQuery);

  if (chartQuery.tableId > 0) {
    query += " AND (cm.sha256 IN (SELECT ";
    query += storedHashColumn("dte", "sha256");
    query += " FROM "
             "difficulty_table_entries dte "
             "WHERE dte.table_id = @table_id AND ";
    query += sqlHashColumnHasValue("dte", "sha256");
    if (chartQuery.exactTableLevel || !chartQuery.tableLevel.empty()) {
      query += " AND dte.level = @table_level";
    }
    query += ") OR cm.md5 IN (SELECT ";
    query += storedHashColumn("dte", "md5");
    query += " FROM difficulty_table_entries dte "
             "WHERE dte.table_id = @table_id AND ";
    query += sqlHashColumnHasValue("dte", "md5");
    if (chartQuery.rawSongData) {
      query += " AND (dte.sha256 IS NULL OR dte.sha256 = '')";
    }
    if (chartQuery.exactTableLevel || !chartQuery.tableLevel.empty()) {
      query += " AND dte.level = @table_level";
    }
    query += "))";
  }

  if (chartMetaQueryHasCourseFilter(chartQuery)) {
    query += " AND (cm.sha256 IN (SELECT ";
    query += storedHashColumn("dce", "sha256");
    query += " FROM "
             "difficulty_course_entries dce "
             "JOIN difficulty_courses dc ON dc.id = dce.course_id "
             "WHERE ";
    query += sqlHashColumnHasValue("dce", "sha256");
    if (chartQuery.courseId > 0) {
      query += " AND dce.course_id = @course_id";
    }
    if (chartQuery.courseTableId > 0) {
      query += " AND dc.table_id = @course_table_id";
    }
    if (chartQuery.courseGroupName.has_value()) {
      query += " AND dc.group_name = @course_group_name";
    }
    query += ") OR cm.md5 IN (SELECT ";
    query += storedHashColumn("dce", "md5");
    query += " FROM difficulty_course_entries dce "
             "JOIN difficulty_courses dc ON dc.id = dce.course_id "
             "WHERE ";
    query += sqlHashColumnHasValue("dce", "md5");
    if (chartQuery.courseId > 0) {
      query += " AND dce.course_id = @course_id";
    }
    if (chartQuery.courseTableId > 0) {
      query += " AND dc.table_id = @course_table_id";
    }
    if (chartQuery.courseGroupName.has_value()) {
      query += " AND dc.group_name = @course_group_name";
    }
    query += "))";
  }

  appendChartMetadataFilters(query, "cm", chartQuery);
  appendChartScoreRankFilter(query, "cm", chartQuery);
  if (chartQuery.clearMarkFilter) {
    query += " AND ";
    query += chartClearMarkPredicate("cm", chartQuery);
  }
  if (chartQuery.favoritesOnly) {
    query += " AND ";
    query += chartFavoriteIndexedPredicate("cm");
  }

  if (!chartQuery.rawSongData) {
    query += " AND ";
    query += preferredChartPredicate("cm");
  }
}

void bindChartMetaFilterParameters(sqlite3_stmt *stmt, int &bindIndex,
                                   const ChartMetaQuery &chartQuery) {
  if (!chartQuery.keyword.empty()) {
    bindSqliteText(stmt, bindIndex++, "%" + chartQuery.keyword + "%");
  }
  bindExactFolderFilter(stmt, bindIndex, chartQuery);
  bindAllowedChartHashes(stmt, bindIndex, chartQuery);
  if (chartQuery.tableId > 0) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.tableId);
    if (chartQuery.exactTableLevel || !chartQuery.tableLevel.empty()) {
      bindSqliteText(stmt, bindIndex++, chartQuery.tableLevel);
    }
  }
  if (chartMetaQueryHasCourseFilter(chartQuery)) {
    if (chartQuery.courseId > 0) {
      sqlite3_bind_int(stmt, bindIndex++, chartQuery.courseId);
    }
    if (chartQuery.courseTableId > 0) {
      sqlite3_bind_int(stmt, bindIndex++, chartQuery.courseTableId);
    }
    if (chartQuery.courseGroupName.has_value()) {
      bindSqliteText(stmt, bindIndex++, *chartQuery.courseGroupName);
    }
  }
  bindCommonChartFilterParameters(stmt, bindIndex, chartQuery);
  if (chartQuery.clearMarkFilter) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.clearMarkRank);
  }
}

void appendDifficultyEntryFilters(std::string &query,
                                  const ChartMetaQuery &chartQuery) {
  query += "WHERE dte.table_id = @table_id";

  if (chartQuery.exactTableLevel || !chartQuery.tableLevel.empty()) {
    query += " AND dte.level = @table_level";
  }
  if (!chartQuery.keyword.empty()) {
    query += " AND ";
    query += kDifficultyEntrySearchText;
    query += " LIKE @text";
  }
  appendExactFolderFilter(query, "cm", chartQuery);
  appendAllowedChartHashes(query, chartQuery);
  appendDifficultyLevelRangeFilter(query, chartQuery);
  appendChartMetadataFilters(query, "cm", chartQuery);
  appendDifficultyEntryScoreRankFilter(query, "dte", "cm", chartQuery);
  if (chartQuery.clearMarkFilter) {
    query += " AND ";
    query += difficultyEntryClearMarkPredicate("dte", "cm", chartQuery);
  }
}

void bindDifficultyEntryFilterParameters(sqlite3_stmt *stmt, int &bindIndex,
                                         const ChartMetaQuery &chartQuery) {
  sqlite3_bind_int(stmt, bindIndex++, chartQuery.tableId);
  if (chartQuery.exactTableLevel || !chartQuery.tableLevel.empty()) {
    bindSqliteText(stmt, bindIndex++, chartQuery.tableLevel);
  }
  if (!chartQuery.keyword.empty()) {
    bindSqliteText(stmt, bindIndex++, "%" + chartQuery.keyword + "%");
  }
  bindExactFolderFilter(stmt, bindIndex, chartQuery);
  bindAllowedChartHashes(stmt, bindIndex, chartQuery);
  if (chartQuery.difficultyMinLevel.has_value()) {
    bindSqliteText(stmt, bindIndex++, *chartQuery.difficultyMinLevel);
  }
  if (chartQuery.difficultyMaxLevel.has_value()) {
    bindSqliteText(stmt, bindIndex++, *chartQuery.difficultyMaxLevel);
  }
  bindCommonChartFilterParameters(stmt, bindIndex, chartQuery);
  if (chartQuery.clearMarkFilter) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.clearMarkRank);
  }
}

void appendDifficultyCourseEntryFilters(std::string &query,
                                        const ChartMetaQuery &chartQuery) {
  query += "WHERE 1 = 1";

  if (chartQuery.courseId > 0) {
    query += " AND dce.course_id = @course_id";
  }
  if (chartQuery.courseTableId > 0) {
    query += " AND dc.table_id = @course_table_id";
  }
  if (chartQuery.courseGroupName.has_value()) {
    query += " AND dc.group_name = @course_group_name";
  }
  if (!chartQuery.keyword.empty()) {
    query += " AND ";
    query += kDifficultyCourseEntrySearchText;
    query += " LIKE @text";
  }
  appendExactFolderFilter(query, "cm", chartQuery);
  appendAllowedChartHashes(query, chartQuery);
  appendChartMetadataFilters(query, "cm", chartQuery);
  appendDifficultyEntryScoreRankFilter(query, "dce", "cm", chartQuery);
  if (chartQuery.clearMarkFilter) {
    query += " AND ";
    query += difficultyEntryClearMarkPredicate("dce", "cm", chartQuery);
  }
}

void bindDifficultyCourseEntryFilterParameters(
    sqlite3_stmt *stmt, int &bindIndex, const ChartMetaQuery &chartQuery) {
  if (chartQuery.courseId > 0) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.courseId);
  }
  if (chartQuery.courseTableId > 0) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.courseTableId);
  }
  if (chartQuery.courseGroupName.has_value()) {
    bindSqliteText(stmt, bindIndex++, *chartQuery.courseGroupName);
  }
  if (!chartQuery.keyword.empty()) {
    bindSqliteText(stmt, bindIndex++, "%" + chartQuery.keyword + "%");
  }
  bindExactFolderFilter(stmt, bindIndex, chartQuery);
  bindAllowedChartHashes(stmt, bindIndex, chartQuery);
  bindCommonChartFilterParameters(stmt, bindIndex, chartQuery);
  if (chartQuery.clearMarkFilter) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.clearMarkRank);
  }
}

int columnInt(sqlite3_stmt *stmt, int idx) {
  return sqlite3_column_type(stmt, idx) == SQLITE_NULL
             ? 0
             : sqlite3_column_int(stmt, idx);
}

std::string columnString(sqlite3_stmt *stmt, int idx) {
  return sqliteColumnString(stmt, idx);
}

bool populateDifficultyTableLabels(sqlite3 *db,
                                   std::span<ChartMetaRecord> records,
                                   std::stop_token stop = {},
                                   const ChartRepository::Session::DifficultyMatch &visit = {}) {
  if (records.empty()) return true;

  // Probe each hash index separately. When a table lists only MD5 hashes,
  // SQLite's statistics can otherwise favor scanning every SHA-256 value
  // (all empty) for each chart in the page.
  constexpr std::size_t kPageSize = 256;
  const auto pageSize = std::min(kPageSize, records.size());
  std::string query = "WITH label_keys(idx, sha256, md5) AS (VALUES ";
  for (std::size_t i = 0; i < pageSize; ++i) {
    if (i) query += ",";
    query += "(" + std::to_string(i) + ",?,?)";
  }
  query += "), matches AS ("
           "SELECT k.idx, 0 AS priority, e.table_id, e.level, e.sort_order "
           "FROM label_keys k CROSS JOIN difficulty_table_entries e "
           "INDEXED BY idx_difficulty_entries_sha256 WHERE e.sha256 = k.sha256 "
           "UNION ALL "
           "SELECT k.idx, 1, e.table_id, e.level, e.sort_order "
           "FROM label_keys k CROSS JOIN difficulty_table_entries e "
           "INDEXED BY idx_difficulty_entries_md5 "
           "WHERE e.md5 = k.md5 AND e.sha256 IS NOT k.sha256) "
           "SELECT m.idx, dt.symbol || m.level AS label, m.table_id, m.level "
           "FROM matches m CROSS JOIN difficulty_tables dt ON dt.id = m.table_id "
           "ORDER BY m.idx, m.priority, m.table_id, m.sort_order, label";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "loading difficulty labels",
                                    logSqlErrorText)) {
    return false;
  }

  // Resetting the statement ends its implicit read transaction. Pin one
  // snapshot across pages so a table refresh cannot mix two sets of labels.
  std::optional<SqliteTransactionHandle> snapshot;
  std::string error;
  if (records.size() > pageSize && sqlite3_get_autocommit(db)) {
    snapshot.emplace(db, "BEGIN", error);
    if (!snapshot->active()) {
      logSqlErrorText("starting difficulty label snapshot", error);
      return false;
    }
  }
  std::unordered_set<std::string> seen;
  while (!records.empty()) {
    checkReadCancelled(stop);
    const auto page = records.first(std::min(pageSize, records.size()));
    // Missing hashes and unused slots on the last page stay NULL. Empty
    // strings would match all the entries with only the other hash.
    sqlite3_clear_bindings(stmt.get());
    int parameter = 0;
    for (const auto &record : page) {
      for (const auto *hash : {&record.meta.SHA256, &record.meta.MD5}) {
        ++parameter;
        const auto key = normalizedHash(*hash);
        if (!key.empty() && !bindSqliteText(stmt.get(), parameter, key)) {
          logSqlError("binding difficulty labels", db);
          return false;
        }
      }
    }

    std::size_t previous = page.size();
    while (stepReadRow(db, stmt.get(), stop)) {
      const auto index =
          static_cast<std::size_t>(sqlite3_column_int(stmt.get(), 0));
      if (index != previous) {
        seen.clear();
        previous = index;
      }
      if (visit) visit(page[index], sqlite3_column_int(stmt, 2), columnString(stmt, 3));
      const auto label = columnString(stmt.get(), 1);
      if (label.empty() || !seen.insert(label).second) continue;
      auto &text = page[index].difficultyTableLabels;
      if (!text.empty()) text += " / ";
      text += label;
    }
    if (sqlite3_reset(stmt.get()) != SQLITE_OK) {
      logSqlError("reading difficulty labels", db);
      for (auto &record : page) record.difficultyTableLabels.clear();
      return false;
    }
    records = records.subspan(page.size());
  }
  if (snapshot && !snapshot->commit(error)) {
    logSqlErrorText("finishing difficulty label snapshot", error);
    return false;
  }
  return true;
}
} // namespace


namespace {
path_t readPath(sqlite3_stmt *stmt, int idx);
bms_parser::ChartMeta readChartMeta(sqlite3_stmt *stmt);
ChartMetaRecord readChartMetaRecord(sqlite3_stmt *stmt);
void selectAllChartMeta(
    sqlite3 *database, std::vector<bms_parser::ChartMeta> &chartMetas);
void selectFavoriteMusicTracks(sqlite3 *database,
                               std::vector<MusicTrackRecord> &tracks);
int countFavoriteCharts(sqlite3 *database);
bool setFavorite(sqlite3 *database, const bms_parser::ChartMeta &chartMeta,
                 bool favorite);
bool setSongReviewFavorite(sqlite3 *database, std::string_view sha256,
                           int favorite);
int countAllChartMeta(sqlite3 *database);
int countSolidArchives(sqlite3 *database);
void queryChartMeta(sqlite3 *database, const ChartMetaQuery &query,
                    std::vector<ChartMetaRecord> &chartMetas,
                    std::stop_token stop = {});
int countChartMeta(sqlite3 *database, const ChartMetaQuery &query);
int findChartMetaIndex(sqlite3 *database, const ChartMetaQuery &query,
                       const std::filesystem::path &path,
                       const std::string &entryHash = {});
std::string difficultyTableLabelsForChart(
    sqlite3 *database, const bms_parser::ChartMeta &meta);
} // namespace

void chart_repository_detail::BumpLibraryRevision(const std::vector<std::filesystem::path> &roots) {
  bumpLibraryRevision(roots);
}

int ChartRepository::Session::CountAllChartMeta() {
  return countAllChartMeta(impl_->database());
}

int ChartRepository::Session::CountSolidArchives() {
  return countSolidArchives(impl_->database());
}

void ChartRepository::Session::SelectAllChartMeta(
    std::vector<bms_parser::ChartMeta> &chartMetas) {
  selectAllChartMeta(impl_->database(), chartMetas);
}

std::vector<ChartFolderRecord>
ChartRepository::Session::SelectFolderRecords() {
  std::vector<ChartFolderRecord> records;
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "SELECT path, date, adddate FROM folder",
          statement, "selecting folder records", logSqlErrorText)) {
    return records;
  }
  while (sqlite3_step(statement.get()) == SQLITE_ROW) {
    std::filesystem::path path(
        utf8_to_path_t(sqliteColumnString(statement.get(), 0)));
    if (!path.empty()) {
      chart_storage_identity::ToAbsolutePath(path);
    }
    records.push_back({
        .path = fspath_to_path_t(path),
        .dateSeconds = sqlite3_column_int64(statement.get(), 1),
        .addDateSeconds = sqlite3_column_int64(statement.get(), 2),
    });
  }
  return records;
}

std::vector<std::filesystem::path>
ChartRepository::Session::SelectChartMetaFolders() {
  std::vector<std::filesystem::path> folders;
  std::string query = "SELECT DISTINCT cm.folder FROM chart_meta cm WHERE ";
  query += "cm.folder != '' AND ";
  query += preferredChartPredicate("cm");
  query += " ORDER BY cm.folder";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(impl_->database(), query, statement,
                                    "selecting chart metadata folders",
                                    logSqlErrorText)) {
    return folders;
  }
  while (sqlite3_step(statement.get()) == SQLITE_ROW) {
    std::filesystem::path path(
        utf8_to_path_t(sqliteColumnString(statement.get(), 0)));
    if (!path.empty()) {
      chart_storage_identity::ToAbsolutePath(path);
      folders.push_back(std::move(path));
    }
  }
  return folders;
}

std::vector<std::filesystem::path>
ChartRepository::Session::SelectRawChartMetaFolders() {
  auto *database = impl_->database();
  SqliteStatementHandle statement;
  const std::string query =
      "SELECT DISTINCT cm.folder, 0 FROM chart_meta cm WHERE cm.folder != '' "
      "UNION ALL SELECT cm.path, 1 FROM chart_meta cm "
      "WHERE cm.folder = '' OR cm.folder IS NULL";
  if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  std::vector<std::filesystem::path> folders;
  std::unordered_set<std::filesystem::path> seen;
  while (true) {
    const int status = sqlite3_step(statement);
    if (status == SQLITE_DONE) break;
    if (status != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(database));
    auto text = columnString(statement, 0);
    std::ranges::replace(text, '\\', '/');
    std::filesystem::path path(utf8_to_path_t(text));
    if (path.empty()) continue;
    chart_storage_identity::ToAbsolutePath(path);
    if (sqlite3_column_int(statement, 1) != 0) path = path.parent_path();
    path = path.lexically_normal();
    while (path.has_relative_path() && path.filename().empty()) {
      path = path.parent_path();
    }
    if (!path.empty() && seen.insert(path).second) {
      folders.push_back(std::move(path));
    }
  }
  std::ranges::sort(folders);
  return folders;
}

void ChartRepository::Session::SelectFavoriteMusicTracks(
    std::vector<MusicTrackRecord> &tracks) {
  selectFavoriteMusicTracks(impl_->database(), tracks);
}

int ChartRepository::Session::CountFavoriteCharts() {
  return countFavoriteCharts(impl_->database());
}

bool ChartRepository::Session::SetFavorite(
    const bms_parser::ChartMeta &chartMeta, bool favorite) {
  return setFavorite(impl_->database(), chartMeta, favorite);
}

bool ChartRepository::Session::SetSongReviewFavorite(
    std::string_view sha256, int favorite) {
  return setSongReviewFavorite(impl_->database(), sha256, favorite);
}

void ChartRepository::Session::QueryChartMeta(
    const ChartMetaQuery &query, std::vector<ChartMetaRecord> &chartMetas,
    std::stop_token stop) {
  checkReadCancelled(stop);
  std::optional<ScoreRepository::PreparedScoreQueryDatabase> prepared;
  if (chartMetaQueryNeedsScoreCache(query)) {
    prepared.emplace(impl_->scoreRepository(), *this);
    if (const auto &error = prepared->error()) {
      checkReadCancelled(stop);
      if (stop.stop_possible()) throw std::runtime_error(*error);
      SDL_Log("SQL error while preparing score query database: %s",
              error->c_str());
      return;
    }
  }
  ScopedReadCancellation cancellation(impl_->database(), stop);
  std::vector<ChartMetaRecord> records;
  queryChartMeta(impl_->database(), query,
                 stop.stop_possible() ? records : chartMetas, stop);
  checkReadCancelled(stop);
  if (stop.stop_possible()) {
    const int status = sqlite3_errcode(impl_->database());
    if (status != SQLITE_OK && status != SQLITE_DONE && status != SQLITE_ROW) {
      throw std::runtime_error(sqlite3_errmsg(impl_->database()));
    }
    chartMetas.insert(chartMetas.end(), std::make_move_iterator(records.begin()),
                       std::make_move_iterator(records.end()));
  }
}

struct ChartSelectorQuerySnapshot {
  std::weak_ptr<ChartSessionStorage> storage;
  std::uint64_t revision;
  std::uint64_t dataVersion;
  sqlite3_int64 changes;
};

struct ChartSelectorQueryResolution {
  std::filesystem::path folder;
  std::string keyword;
  std::string mode;
  std::string difficulty;
  std::size_t count;
  bool includeHidden;
  bool broadFolder;
  ChartSelectorQuerySnapshot snapshot;
  std::weak_ptr<const ScoreBestCache> validatedDurationScores;
  int validatedLongNoteMode;

  bool matchesFilters(const ChartSelectorQuery &query) const {
    return folder == query.recursiveFolder && keyword == query.keyword &&
           mode == query.modeFilter && difficulty == query.difficultyFilter &&
           includeHidden == query.includeHidden;
  }
};

namespace {

constexpr std::array<std::string_view, 10> kSelectorModes{
    "ALL", "7KEY", "14KEY", "9KEY", "5KEY", "10KEY", "24KEY", "48KEY",
    "SINGLE", "DOUBLE"};
constexpr std::array<std::string_view, 9> kSelectorDifficulties{
    "ALL", "BEGINNER", "NORMAL", "HYPER", "ANOTHER", "INSANE",
    "SCRATCH CHART", "LONG NOTE CHART", "SPEED CHANGE CHART"};

std::size_t selectorFilterIndex(const auto &values, std::string_view value) {
  const auto found = std::ranges::find(values, value);
  return found == values.end() ? 0 : std::distance(values.begin(), found);
}

std::string selectorModePredicate(std::size_t mode) {
  constexpr std::array<std::string_view, 10> predicates{
      "1", "cm.keys = 7", "cm.keys = 14", "cm.keys = 9", "cm.keys = 5",
      "cm.keys = 10", "cm.keys = 24", "cm.keys = 48", "cm.keys IN (5,7)",
      "cm.keys IN (10,14)"};
  return "(" + std::string(predicates[mode]) +
         " OR COALESCE(cm.keys,0) NOT IN (5,7,9,10,14,24,48))";
}

std::string selectorDifficultyPredicate(std::size_t difficulty) {
  constexpr std::array<std::string_view, 9> predicates{
      "1", "COALESCE(cm.total_notes,0) < 250",
      "cm.total_notes >= 250 AND cm.total_notes < 600",
      "cm.total_notes >= 600 AND cm.total_notes < 1000",
      "cm.total_notes >= 1000 AND cm.total_notes < 2000",
      "cm.total_notes >= 2000",
      "cm.total_notes > 0 AND (COALESCE(cm.total_scratch_notes,0) + "
      "COALESCE(cm.total_backspin_notes,0)) * 8 >= cm.total_notes",
      "cm.total_notes > 0 AND (COALESCE(cm.total_long_notes,0) + "
      "COALESCE(cm.total_backspin_notes,0)) * 20 >= cm.total_notes",
      "COALESCE(cm.min_bpm,0) != COALESCE(cm.max_bpm,0) OR "
      "cm.has_scroll_change != 0 OR cm.has_bpm_stop != 0"};
  return "(" + std::string(predicates[difficulty]) + ")";
}

bool selectorTitleSort(std::string_view sort) {
  return sort != "ARTIST" && sort != "BPM" && sort != "LENGTH" &&
         sort != "LEVEL" && sort != "CLEAR" && sort != "SCORE" &&
         sort != "MISSCOUNT" && sort != "DURATION" && sort != "LASTUPDATE" &&
         sort != "RIVALCOMPARE_CLEAR" && sort != "RIVALCOMPARE_SCORE";
}

ChartMetaQuery selectorFilter(const ChartSelectorQuery &query) {
  ChartMetaQuery folder;
  if (!query.recursiveFolder.empty() || query.keyword.empty()) {
    folder.recursiveFolder = query.recursiveFolder;
  }
  folder.keyword = query.keyword;
  return folder;
}

std::string selectorFrom(const ChartSelectorQuery &query, bool filter = true,
                          bool ordered = false) {
  const auto folder = selectorFilter(query);
  std::string sql = " FROM chart_meta cm";
  if (ordered && selectorTitleSort(query.sortId) &&
      (!query.resolution || query.resolution->folder != query.recursiveFolder ||
       query.resolution->broadFolder)) {
    sql += " INDEXED BY idx_chart_meta_selector_title";
  }
  sql += " WHERE 1 = 1";
  appendExactFolderFilter(sql, "cm", folder);
  appendKeywordFilter(sql, "cm", query.keyword);
  sql += " AND cm.path = (SELECT representative.path FROM chart_meta "
         "representative WHERE representative.sha256 = cm.sha256";
  appendExactFolderFilter(sql, "representative", folder);
  appendKeywordFilter(sql, "representative", query.keyword);
  sql += " ORDER BY representative.title COLLATE NOCASE ASC, "
         "representative.path ASC LIMIT 1)";
  if (filter && !query.includeHidden) {
    sql += " AND (" + songReviewFavoriteColumnExpr("cm") + " & 12) = 0 AND ";
    sql += selectorModePredicate(selectorFilterIndex(kSelectorModes,
                                                     query.modeFilter));
    sql += " AND " + selectorDifficultyPredicate(selectorFilterIndex(
        kSelectorDifficulties, query.difficultyFilter));
  }
  return sql;
}

std::string selectorCount(const ChartSelectorQuery &query, bool broadFolder) {
  if (!query.includeHidden &&
      (selectorFilterIndex(kSelectorModes, query.modeFilter) != 0 ||
       selectorFilterIndex(kSelectorDifficulties, query.difficultyFilter) != 0)) {
    return "SELECT COUNT(*)" + selectorFrom(query);
  }
  const auto folder = selectorFilter(query);
  std::string sql = "SELECT COUNT(*) FROM (SELECT cm.sha256 FROM chart_meta cm";
  if (broadFolder) sql += " INDEXED BY idx_chart_meta_selector_representative";
  sql += " WHERE 1 = 1";
  appendExactFolderFilter(sql, "cm", folder);
  appendKeywordFilter(sql, "cm", query.keyword);
  sql += " GROUP BY cm.sha256) cm";
  if (!query.includeHidden) {
    const auto filtered = sql + " WHERE (" + songReviewFavoriteColumnExpr("cm") +
                          " & 12) = 0";
    if (!broadFolder) return filtered;
    return "SELECT CASE WHEN NOT EXISTS (SELECT 1 FROM review WHERE "
           "(favorite & 12) != 0) THEN (" + sql + ") ELSE (" + filtered + ") END";
  }
  return sql;
}

class SelectorReadQuery {
public:
  SelectorReadQuery(sqlite3 *database, const ChartSelectorQuery &query,
                    const std::string &sql, std::stop_token stop,
                    bool bindFolder = true)
      : database_(database), stop_(stop) {
    checkReadCancelled(stop_);
    if (prepareSqliteStatement(database_, sql, statement_) != SQLITE_OK) fail();
    if (bindFolder && sqlite3_bind_parameter_index(statement_, "@recursive_folder")) {
      auto root = chart_storage_identity::StoredFolderPathText(query.recursiveFolder);
      std::ranges::replace(root, '\\', '/');
      while (!root.empty() && root.back() == '/') root.pop_back();
      bind("@recursive_folder", root);
    }
    if (sqlite3_bind_parameter_index(statement_, "@text")) {
      bind("@text", "%" + query.keyword + "%");
    }
  }

  void bind(const char *name, const std::string &value) {
    const int index = sqlite3_bind_parameter_index(statement_, name);
    if (!index || sqlite3_bind_text64(statement_, index, value.data(), value.size(),
                                     SQLITE_TRANSIENT, SQLITE_UTF8) != SQLITE_OK) fail();
  }

  void bind(const char *name, std::size_t value) {
    if (value > static_cast<std::size_t>(std::numeric_limits<sqlite3_int64>::max())) {
      throw std::out_of_range("selector page bound exceeds SQLite integer range");
    }
    const int index = sqlite3_bind_parameter_index(statement_, name);
    if (!index || sqlite3_bind_int64(statement_, index, value) != SQLITE_OK) fail();
  }

  bool next() {
    checkReadCancelled(stop_);
    const int status = sqlite3_step(statement_);
    checkReadCancelled(stop_);
    if (status != SQLITE_ROW && status != SQLITE_DONE) fail();
    return status == SQLITE_ROW;
  }

  sqlite3_stmt *get() const { return statement_.get(); }

private:
  [[noreturn]] void fail() const {
    throw std::runtime_error(sqlite3_errmsg(database_));
  }

  sqlite3 *database_;
  std::stop_token stop_;
  SqliteStatementHandle statement_;
};

ChartSelectorQuerySnapshot readSelectorSnapshot(
    sqlite3 *database, const std::shared_ptr<ChartSessionStorage> &storage,
    const ChartSelectorQuery &query, std::stop_token stop) {
  const auto revision = gLibraryRevision.load(std::memory_order_acquire);
  const auto changes = sqlite3_total_changes64(database);
  SelectorReadQuery version(database, query, "PRAGMA main.data_version", stop, false);
  if (!version.next()) throw std::runtime_error("selector database version missing");
  return {storage, revision,
          static_cast<std::uint64_t>(sqlite3_column_int64(version.get(), 0)), changes};
}

void validateSelectorSnapshot(const ChartSelectorQuerySnapshot &expected,
                              const ChartSelectorQuerySnapshot &current) {
  const auto storage = expected.storage.lock();
  if (!storage || storage != current.storage.lock() ||
      expected.revision != current.revision ||
      expected.dataVersion != current.dataVersion || expected.changes != current.changes) {
    throw std::runtime_error("The library changed while loading this folder. Reopen it to retry.");
  }
}

bool selectorFolderIsBroad(sqlite3 *database, const ChartSelectorQuery &query,
                            std::stop_token stop) {
  if (query.recursiveFolder.empty() && !query.keyword.empty()) return true;
  std::size_t threshold = 128;
  {
    SelectorReadQuery total(database, query, "SELECT COUNT(*) FROM chart_meta",
                             stop, false);
    if (!total.next()) throw std::runtime_error("selector library count missing");
    threshold = std::max(threshold,
        static_cast<std::size_t>(sqlite3_column_int64(total.get(), 0)) / 16);
  }
  ChartMetaQuery folder;
  folder.recursiveFolder = query.recursiveFolder;
  std::string sql = "SELECT COUNT(*) FROM (SELECT 1 FROM chart_meta cm WHERE 1 = 1";
  appendExactFolderFilter(sql, "cm", folder);
  sql += " LIMIT @selector_limit)";
  SelectorReadQuery probe(database, query, sql, stop);
  probe.bind("@selector_limit", threshold);
  if (!probe.next()) throw std::runtime_error("selector folder count missing");
  return static_cast<std::size_t>(sqlite3_column_int64(probe.get(), 0)) >= threshold;
}

bool selectorScoreSort(std::string_view sort) {
  return sort == "CLEAR" || sort == "SCORE" || sort == "MISSCOUNT" ||
         sort == "DURATION" || sort == "LASTUPDATE";
}

class SelectorScoreFunction {
public:
  SelectorScoreFunction(sqlite3 *database, const ChartSelectorQuery &query)
      : database_(database), query_(query), active_(selectorScoreSort(query.sortId)) {
    if (active_ && sqlite3_create_function_v2(database_, "selector_score", 4,
        SQLITE_UTF8 | SQLITE_DETERMINISTIC, this, evaluate, nullptr, nullptr,
        nullptr) != SQLITE_OK) {
      throw std::runtime_error(sqlite3_errmsg(database_));
    }
  }

  ~SelectorScoreFunction() {
    if (active_) sqlite3_create_function_v2(database_, "selector_score", 4,
        SQLITE_UTF8, nullptr, nullptr, nullptr, nullptr, nullptr);
  }

private:
  static void evaluate(sqlite3_context *context, int, sqlite3_value **values) {
    try {
      const auto &query = static_cast<SelectorScoreFunction *>(
          sqlite3_user_data(context))->query_;
      const auto *text = reinterpret_cast<const char *>(sqlite3_value_text(values[0]));
      const std::string hash = text ? std::string(text, sqlite3_value_bytes(values[0]))
                                    : std::string{};
      const int mode = scoreLongNoteModeForClearLamp(sqlite3_value_int(values[1]),
          sqlite3_value_int(values[2]), sqlite3_value_int(values[3]),
          query.selectedLongNoteMode);
      const auto score = query.best ? query.best->bestForHash(hash, mode) : std::nullopt;
      if (!score) { sqlite3_result_null(context); return; }
      if (query.sortId == "SCORE") {
        const int notes = score->maxScore / 2;
        if (notes) sqlite3_result_double(context, static_cast<double>(score->score) / notes);
        else sqlite3_result_null(context);
      } else if (query.sortId == "DURATION") {
        if (score->averageJudgeMicros) sqlite3_result_int64(context, *score->averageJudgeMicros);
        else sqlite3_result_null(context);
      } else if (query.sortId == "LASTUPDATE") {
        sqlite3_result_int64(context, score->lastPlayedUnixSeconds.value_or(0));
      } else if (query.sortId == "MISSCOUNT") {
        sqlite3_result_int(context, score->badPoints.value_or(0));
      } else {
        const int rank = query.clears ? query.clears->bestRankForHash(hash, mode)
                                     : score->clearType;
        sqlite3_result_int(context, musicSelectLampOrder(beatorajaSongClearType(rank)));
      }
    } catch (const std::exception &error) {
      sqlite3_result_error(context, error.what(), -1);
    } catch (...) {
      sqlite3_result_error(context, "selector score lookup failed", -1);
    }
  }

  sqlite3 *database_;
  const ChartSelectorQuery &query_;
  bool active_;
};

class SelectorRandomFunction {
public:
  SelectorRandomFunction(sqlite3 *database, const ChartSelectorQuery &query)
      : database_(database), query_(query) {
    if (sqlite3_create_function_v2(database_, "selector_random_flags", 4,
        SQLITE_UTF8 | SQLITE_DETERMINISTIC, this, evaluate, nullptr, nullptr,
        nullptr) != SQLITE_OK) {
      throw std::runtime_error(sqlite3_errmsg(database_));
    }
  }
  ~SelectorRandomFunction() {
    sqlite3_create_function_v2(database_, "selector_random_flags", 4,
        SQLITE_UTF8, nullptr, nullptr, nullptr, nullptr, nullptr);
  }
private:
  static void evaluate(sqlite3_context *context, int, sqlite3_value **values) {
    try {
      const auto &query = static_cast<SelectorRandomFunction *>(
          sqlite3_user_data(context))->query_;
      const auto *text = reinterpret_cast<const char *>(sqlite3_value_text(values[0]));
      const std::string hash = text ? std::string(text, sqlite3_value_bytes(values[0]))
                                    : std::string{};
      const int mode = scoreLongNoteModeForClearLamp(sqlite3_value_int(values[1]),
          sqlite3_value_int(values[2]), sqlite3_value_int(values[3]),
          query.selectedLongNoteMode);
      const auto score = query.best ? query.best->bestForHash(hash, mode) : std::nullopt;
      const int rank = query.clears ? query.clears->bestRankForHash(hash, mode)
          : score ? score->clearType : kNoClearTypeRank;
      int flags = 0;
      for (const auto filter : kChartSelectorRandomFilters) {
        if (chartSelectorRandomFilterMatches(filter, score ? score->playCount : 0,
                                              beatorajaSongClearType(rank))) {
          flags |= 1 << static_cast<int>(filter);
        }
      }
      sqlite3_result_int(context, flags);
    } catch (const std::exception &error) {
      sqlite3_result_error(context, error.what(), -1);
    } catch (...) {
      sqlite3_result_error(context, "random selection score lookup failed", -1);
    }
  }
  sqlite3 *database_;
  const ChartSelectorQuery &query_;
};

const std::string kSelectorRandomFlags =
    "selector_random_flags(cm.sha256,cm.ln_mode,cm.total_long_notes,cm.total_backspin_notes)";

const std::string kSelectorScore =
    "selector_score(cm.sha256,cm.ln_mode,cm.total_long_notes,cm.total_backspin_notes)";

std::string selectorOrder(const ChartSelectorQuery &query, bool reverse = false) {
  const std::string direction = reverse ? " DESC, " : " ASC, ";
  std::string order;
  if (query.sortId == "ARTIST") order = "lower(COALESCE(cm.artist,''))" + direction;
  else if (query.sortId == "BPM") order = "COALESCE(cm.max_bpm,0)" + direction;
  else if (query.sortId == "LENGTH") order = "COALESCE(cm.length,0)" + direction;
  else if (query.sortId == "LEVEL") {
    order = "COALESCE(cm.level,0)" + direction + "COALESCE(cm.difficulty,0)" + direction;
  } else if (selectorScoreSort(query.sortId)) {
    order = kSelectorScore + (reverse ? " DESC NULLS FIRST, " : " ASC NULLS LAST, ");
  } else if (query.sortId != "RIVALCOMPARE_CLEAR" &&
             query.sortId != "RIVALCOMPARE_SCORE") {
    order = "lower(COALESCE(cm.title,''))" + direction +
            "COALESCE(cm.difficulty,0)" + direction;
  }
  return order + (reverse ? "cm.title COLLATE NOCASE ASC, cm.path ASC"
                          : "cm.title COLLATE NOCASE DESC, cm.path DESC");
}

void validateSelectorDuration(sqlite3 *database, const ChartSelectorQuery &query,
                              std::stop_token stop) {
  if (query.sortId != "DURATION" || !query.best) return;
  // Pages and index lookups validate the SQLite snapshot before reaching
  // this point. Reuse the range only for that exact immutable score cache.
  if (const auto &resolved = query.resolution;
      resolved && resolved->matchesFilters(query) &&
      resolved->validatedLongNoteMode == query.selectedLongNoteMode &&
      resolved->validatedDurationScores.lock() == query.best) {
    return;
  }
  SelectorReadQuery range(database, query,
      "SELECT MIN(" + kSelectorScore + "), MAX(" + kSelectorScore + ")" +
      selectorFrom(query), stop);
  if (!range.next()) throw std::runtime_error("selector duration range missing");
  const auto minimum = sqlite3_column_int64(range.get(), 0);
  const auto maximum = sqlite3_column_int64(range.get(), 1);
  if (static_cast<std::uint64_t>(maximum) - static_cast<std::uint64_t>(minimum) >
      static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max())) {
    throw ChartSelectorDurationCompatibilityRequired();
  }
}

}

std::size_t ChartRepository::Session::ResolveChartSelectorQuery(
    ChartSelectorQuery &query, std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  ChartSelectorQuery resolved = query;
  resolved.resolution.reset();
  resolved.includeHidden = false;
  const auto snapshot = readSelectorSnapshot(database, impl_->storage, resolved, stop);
  const bool broadFolder = selectorFolderIsBroad(database, resolved, stop);
  const auto publish = [&](std::size_t count) {
    validateSelectorSnapshot(snapshot,
        readSelectorSnapshot(database, impl_->storage, resolved, stop));
    resolved.resolution = std::make_shared<ChartSelectorQueryResolution>(
        ChartSelectorQueryResolution{resolved.recursiveFolder, resolved.keyword, resolved.modeFilter,
            resolved.difficultyFilter, count, resolved.includeHidden, broadFolder, snapshot,
            resolved.sortId == "DURATION" ? resolved.best : nullptr,
            resolved.selectedLongNoteMode});
    query = std::move(resolved);
    return count;
  };
  std::size_t size = 0;
  {
    SelectorReadQuery count(database, resolved,
        selectorCount(resolved, broadFolder), stop);
    if (!count.next()) throw std::runtime_error("selector count missing");
    size = static_cast<std::size_t>(sqlite3_column_int64(count.get(), 0));
  }
  if (!size) {
    std::string masks = "SELECT (0";
    for (std::size_t mode = 0; mode < kSelectorModes.size(); ++mode) {
      masks += " | ((" + selectorModePredicate(mode) + ") << " + std::to_string(mode) + ")";
    }
    masks += "), (0";
    for (std::size_t difficulty = 0; difficulty < kSelectorDifficulties.size(); ++difficulty) {
      masks += " | (COALESCE(" + selectorDifficultyPredicate(difficulty) + ",0) << " +
               std::to_string(difficulty) + ")";
    }
    masks += "), (" + songReviewFavoriteColumnExpr("cm") + " & 12) != 0, COUNT(*)";
    masks += selectorFrom(resolved, false) + " GROUP BY 1,2,3";
    SelectorReadQuery available(database, resolved, masks, stop);
    std::array<std::array<std::size_t, 10>, 9> counts{};
    std::size_t total = 0;
    while (available.next()) {
      const int modes = sqlite3_column_int(available.get(), 0);
      const int difficulties = sqlite3_column_int(available.get(), 1);
      const auto rows = static_cast<std::size_t>(sqlite3_column_int64(available.get(), 3));
      total += rows;
      if (sqlite3_column_int(available.get(), 2)) continue;
      for (std::size_t difficulty = 0; difficulty < kSelectorDifficulties.size(); ++difficulty) {
        for (std::size_t mode = 0; mode < kSelectorModes.size(); ++mode) {
          if ((modes & (1 << mode)) && (difficulties & (1 << difficulty))) {
            counts[difficulty][mode] += rows;
          }
        }
      }
    }
    if (!total) return publish(0);
    const auto modeStart = selectorFilterIndex(kSelectorModes, query.modeFilter);
    const auto difficultyStart = selectorFilterIndex(kSelectorDifficulties, query.difficultyFilter);
    for (std::size_t difficultyTrial = 0; difficultyTrial < kSelectorDifficulties.size() && !size;
         ++difficultyTrial) {
      const auto difficulty = (difficultyStart + difficultyTrial) % kSelectorDifficulties.size();
      for (std::size_t modeTrial = 0; modeTrial < kSelectorModes.size(); ++modeTrial) {
        const auto mode = (modeStart + modeTrial) % kSelectorModes.size();
        if ((size = counts[difficulty][mode])) {
          resolved.modeFilter = kSelectorModes[mode];
          resolved.difficultyFilter = kSelectorDifficulties[difficulty];
          break;
        }
      }
    }
    if (!size) { resolved.includeHidden = true; size = total; }
  } else {
    resolved.modeFilter = kSelectorModes[selectorFilterIndex(kSelectorModes, query.modeFilter)];
    resolved.difficultyFilter = kSelectorDifficulties[selectorFilterIndex(kSelectorDifficulties,
                                                                       query.difficultyFilter)];
  }
  SelectorScoreFunction score(database, resolved);
  validateSelectorDuration(database, resolved, stop);
  checkReadCancelled(stop);
  return publish(size);
}

std::vector<ChartMetaRecord> ChartRepository::Session::SelectChartSelectorPage(
    const ChartSelectorQuery &query, std::size_t offset, std::size_t limit,
    std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  const auto snapshot = readSelectorSnapshot(database, impl_->storage, query, stop);
  if (query.resolution) validateSelectorSnapshot(query.resolution->snapshot, snapshot);
  SelectorScoreFunction score(database, query);
  validateSelectorDuration(database, query, stop);
  bool reverse = false;
  if (const auto &resolved = query.resolution;
      resolved && resolved->matchesFilters(query)) {
    if (offset >= resolved->count) { offset = 0; limit = 0; }
    else {
      limit = std::min(limit, resolved->count - offset);
      const auto fromEnd = resolved->count - offset - limit;
      if (fromEnd < offset) { reverse = true; offset = fromEnd; }
    }
  }
  std::string sql = "SELECT ";
  sql += kChartMetaSelectColumns;
  sql += ", '', 0, " + chartFavoriteColumnExpr("cm") + ", " +
         songReviewFavoriteColumnExpr("cm") + ", '', '', NULL";
  sql += selectorFrom(query, true, true) + " ORDER BY " + selectorOrder(query, reverse) +
         " LIMIT @selector_limit OFFSET @selector_offset";
  SelectorReadQuery page(database, query, sql, stop);
  page.bind("@selector_limit", limit);
  page.bind("@selector_offset", offset);
  std::vector<ChartMetaRecord> records;
  while (page.next()) records.push_back(readChartMetaRecord(page.get()));
  validateSelectorSnapshot(snapshot,
      readSelectorSnapshot(database, impl_->storage, query, stop));
  if (reverse) std::ranges::reverse(records);
  return records;
}

std::array<std::size_t, 3> ChartRepository::Session::CountChartSelectorRandomCandidates(
    const ChartSelectorQuery &query, std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  const auto snapshot = readSelectorSnapshot(database, impl_->storage, query, stop);
  if (query.resolution) validateSelectorSnapshot(query.resolution->snapshot, snapshot);
  SelectorRandomFunction random(database, query);
  SelectorReadQuery groups(database, query,
      "SELECT " + kSelectorRandomFlags + ", COUNT(*)" + selectorFrom(query) + " GROUP BY 1", stop);
  std::array<std::size_t, 3> counts{};
  while (groups.next()) {
    const int flags = sqlite3_column_int(groups.get(), 0);
    const auto count = static_cast<std::size_t>(sqlite3_column_int64(groups.get(), 1));
    for (std::size_t index = 0; index < counts.size(); ++index) {
      if (flags & (1 << index)) counts[index] += count;
    }
  }
  validateSelectorSnapshot(snapshot,
      readSelectorSnapshot(database, impl_->storage, query, stop));
  return counts;
}

std::array<int, 3> ChartRepository::Session::RandomChartMetaIndices(
    const ChartMetaQuery &query, const ScoreBestCache &best,
    const ScoreClearRankCache &clears, std::stop_token stop) {
  checkReadCancelled(stop);
  std::array<int, 3> selected{-1, -1, -1};
  if (query.solidArchivesOnly || chartMetaQueryHasCourseFilter(query)) return selected;
  auto *database = impl_->database();
  std::optional<ScoreRepository::PreparedScoreQueryDatabase> prepared;
  if (chartMetaQueryNeedsScoreCache(query)) {
    prepared.emplace(impl_->scoreRepository(), *this);
    if (const auto &error = prepared->error()) throw std::runtime_error(*error);
  }
  ScopedReadCancellation cancellation(database, stop);
  // Keep the same row order and missing-entry positions as QueryChartMeta.
  // Reservoir sampling retains only three indices and reads no chart payloads.
  const bool table = chartMetaQueryUsesDifficultyEntries(query);
  std::string sql = "SELECT COALESCE(cm.path, '') != '', ";
  sql += table ? "COALESCE(NULLIF(dte.sha256, ''), cm.sha256, '')" : "cm.sha256";
  sql += ", cm.ln_mode, cm.total_long_notes, cm.total_backspin_notes";
  if (table) {
    sql += " FROM difficulty_table_entries dte "
           "JOIN difficulty_tables dt ON dt.id = dte.table_id "
           "LEFT JOIN chart_meta cm ON cm.path = ";
    sql += matchedChartPathSubquery("dte", true) + " ";
    appendDifficultyEntryFilters(sql, query);
    appendDifficultyEntryOrderBy(sql, query);
  } else {
    sql += " FROM chart_meta cm WHERE 1 = 1";
    appendChartMetaFilters(sql, query);
    appendChartMetaOrderBy(sql, query, "cm");
  }
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database, sql, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  int bindIndex = 1;
  if (table) bindDifficultyEntryFilterParameters(statement, bindIndex, query);
  else bindChartMetaFilterParameters(statement, bindIndex, query);
  static thread_local std::mt19937_64 random(std::random_device{}());
  std::array<int, 3> counts{};
  int index = 0;
  while (stepReadRow(database, statement, stop)) {
    if (sqlite3_column_int(statement, 0)) {
      const auto hash = columnString(statement, 1);
      const int mode = scoreLongNoteModeForClearLamp(sqlite3_column_int(statement, 2),
          sqlite3_column_int(statement, 3), sqlite3_column_int(statement, 4),
          query.selectedLongNoteMode);
      const auto score = best.bestForHash(hash, mode);
      const int lamp = beatorajaSongClearType(clears.bestRankForHash(hash, mode));
      for (const auto filter : kChartSelectorRandomFilters) {
        const auto category = static_cast<std::size_t>(filter);
        if (chartSelectorRandomFilterMatches(filter, score ? score->playCount : 0, lamp) &&
            std::uniform_int_distribution<int>(1, ++counts[category])(random) == 1) {
          selected[category] = index;
        }
      }
    }
    ++index;
  }
  checkReadCancelled(stop);
  const int status = sqlite3_errcode(database);
  if (status != SQLITE_OK && status != SQLITE_DONE) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  if (counts[0] < 2) selected[0] = -1;
  return selected;
}

std::array<bool, 3> ChartRepository::Session::RandomChartMetaAvailability(
    const ChartMetaQuery &inputQuery, const ScoreBestCache &best,
    const ScoreClearRankCache &clears, std::stop_token stop) {
  checkReadCancelled(stop);
  ChartMetaQuery query = inputQuery;
  query.sortCriterion = ChartRecordSortCriterion::Default;
  std::array<bool, 3> selected{};
  if (query.solidArchivesOnly || chartMetaQueryHasCourseFilter(query)) return selected;
  auto *database = impl_->database();
  std::optional<ScoreRepository::PreparedScoreQueryDatabase> prepared;
  if (chartMetaQueryNeedsScoreCache(query)) {
    prepared.emplace(impl_->scoreRepository(), *this);
    if (const auto &error = prepared->error()) throw std::runtime_error(*error);
  }
  ScopedReadCancellation cancellation(database, stop);
  // Existence is independent of order; stop once all thresholds are met.
  const bool table = chartMetaQueryUsesDifficultyEntries(query);
  std::string sql = "SELECT COALESCE(cm.path, '') != '', ";
  sql += table ? "COALESCE(NULLIF(dte.sha256, ''), cm.sha256, '')" : "cm.sha256";
  sql += ", cm.ln_mode, cm.total_long_notes, cm.total_backspin_notes";
  if (table) {
    sql += " FROM difficulty_table_entries dte "
           "JOIN difficulty_tables dt ON dt.id = dte.table_id "
           "LEFT JOIN chart_meta cm ON cm.path = ";
    sql += matchedChartPathSubquery("dte", true) + " ";
    appendDifficultyEntryFilters(sql, query);
  } else {
    sql += " FROM chart_meta cm WHERE 1 = 1";
    appendChartMetaFilters(sql, query);
  }
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database, sql, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  int bindIndex = 1;
  if (table) bindDifficultyEntryFilterParameters(statement, bindIndex, query);
  else bindChartMetaFilterParameters(statement, bindIndex, query);
  std::array<int, 3> counts{};
  while (stepReadRow(database, statement, stop)) {
    if (sqlite3_column_int(statement, 0)) {
      const auto hash = columnString(statement, 1);
      const int mode = scoreLongNoteModeForClearLamp(sqlite3_column_int(statement, 2),
          sqlite3_column_int(statement, 3), sqlite3_column_int(statement, 4),
          query.selectedLongNoteMode);
      const auto score = best.bestForHash(hash, mode);
      const int lamp = beatorajaSongClearType(clears.bestRankForHash(hash, mode));
      for (const auto filter : kChartSelectorRandomFilters) {
        const auto category = static_cast<std::size_t>(filter);
        if (!selected[category] &&
            chartSelectorRandomFilterMatches(filter, score ? score->playCount : 0, lamp)) {
          selected[category] = ++counts[category] >= (category == 0 ? 2 : 1);
        }
      }
    }
    if (selected[0] && selected[1] && selected[2]) break;
  }
  checkReadCancelled(stop);
  const int status = sqlite3_errcode(database);
  if (status != SQLITE_OK && status != SQLITE_DONE && status != SQLITE_ROW) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  return selected;
}

std::optional<ChartMetaRecord> ChartRepository::Session::SelectChartSelectorRandomCandidate(
    const ChartSelectorQuery &query, ChartSelectorRandomFilter filter,
    std::size_t offset, std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  const auto snapshot = readSelectorSnapshot(database, impl_->storage, query, stop);
  if (query.resolution) validateSelectorSnapshot(query.resolution->snapshot, snapshot);
  SelectorRandomFunction random(database, query);
  auto candidateFrom = selectorFrom(query);
  const std::string from = " FROM chart_meta cm";
  candidateFrom.insert(from.size(), " INDEXED BY idx_chart_meta_path");
  const auto candidate = "SELECT cm.path" + candidateFrom + " AND (" +
      kSelectorRandomFlags + " & " + std::to_string(1 << static_cast<int>(filter)) +
      ") != 0 ORDER BY cm.path LIMIT 1 OFFSET @selector_offset";
  // Stream candidate identities in index order, then hydrate only the winner.
  // Sorting rich rows before applying a random offset would scale with the pool.
  std::string sql = "SELECT ";
  sql += kChartMetaSelectColumns;
  sql += ", '', 0, " + chartFavoriteColumnExpr("cm") + ", " +
         songReviewFavoriteColumnExpr("cm") + ", '', '', NULL";
  sql += " FROM chart_meta cm WHERE cm.path = (" + candidate + ")";
  SelectorReadQuery selected(database, query, sql, stop);
  selected.bind("@selector_offset", offset);
  std::optional<ChartMetaRecord> record;
  if (selected.next()) record = readChartMetaRecord(selected.get());
  validateSelectorSnapshot(snapshot,
      readSelectorSnapshot(database, impl_->storage, query, stop));
  return record;
}

std::optional<std::size_t> ChartRepository::Session::FindChartSelectorIndex(
    const ChartSelectorQuery &query, std::string_view identity, std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  const auto snapshot = readSelectorSnapshot(database, impl_->storage, query, stop);
  if (query.resolution) validateSelectorSnapshot(query.resolution->snapshot, snapshot);
  SelectorScoreFunction score(database, query);
  validateSelectorDuration(database, query, stop);
  std::string predicate = "0";
  std::string key;
  if (identity.starts_with("sha256:")) {
    predicate = "sha256 != '' AND sha256 = @selector_identity";
    key = identity.substr(7);
  } else if (identity.starts_with("md5:")) {
    predicate = "sha256 = '' AND md5 != '' AND md5 = @selector_identity";
    key = identity.substr(4);
  } else if (identity.starts_with("path:")) {
    predicate = "sha256 = '' AND md5 = ''";
  }
  std::string targetPath;
  {
    SelectorReadQuery target(database, query,
        "SELECT cm.path" + selectorFrom(query) + " AND " + predicate + " LIMIT 1", stop);
    if (predicate.find("@selector_identity") != std::string::npos) {
      target.bind("@selector_identity", key);
    }
    if (target.next()) targetPath = sqliteColumnString(target.get(), 0);
    if (!targetPath.empty() && identity.starts_with("path:")) {
      std::filesystem::path absolute(utf8_to_path_t(targetPath));
      chart_storage_identity::ToAbsolutePath(absolute);
      if (fspath_to_utf8(absolute.lexically_normal()) != identity.substr(5)) targetPath.clear();
    }
  }
  if (targetPath.empty()) {
    validateSelectorSnapshot(snapshot,
        readSelectorSnapshot(database, impl_->storage, query, stop));
    return std::nullopt;
  }
  const std::string sql = "SELECT position FROM (SELECT cm.path, "
      "ROW_NUMBER() OVER (ORDER BY " + selectorOrder(query) + ") - 1 AS position" +
      selectorFrom(query, true, true) + ") WHERE path = @selector_identity LIMIT 1";
  SelectorReadQuery find(database, query, sql, stop);
  find.bind("@selector_identity", targetPath);
  std::optional<std::size_t> result;
  if (find.next()) {
    result = static_cast<std::size_t>(sqlite3_column_int64(find.get(), 0));
    (void)find.next();
  }
  validateSelectorSnapshot(snapshot,
      readSelectorSnapshot(database, impl_->storage, query, stop));
  return result;
}

void ChartRepository::Session::VisitRawPhysicalFolderStatistics(
    const std::filesystem::path &recursiveFolder,
    const std::function<void(const ChartFolderStatisticsRow &)> &visitor,
    std::stop_token stop, const std::string &keyword) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  ChartMetaQuery filter;
  if (!recursiveFolder.empty() || keyword.empty()) filter.recursiveFolder = recursiveFolder;
  std::string query =
      "SELECT cm.sha256, cm.keys, cm.ln_mode, cm.total_long_notes, "
      "cm.total_backspin_notes, cm.path FROM chart_meta cm WHERE 1 = 1";
  appendKeywordFilter(query, "cm", keyword);
  appendExactFolderFilter(query, "cm", filter);
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  int bindIndex = 1;
  if (!keyword.empty()) bindSqliteText(statement, bindIndex++, "%" + keyword + "%");
  bindExactFolderFilter(statement, bindIndex, filter);
  while (true) {
    checkReadCancelled(stop);
    const int status = sqlite3_step(statement);
    checkReadCancelled(stop);
    if (status == SQLITE_DONE) break;
    if (status != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(database));
    const auto *sha256 = sqlite3_column_text(statement, 0);
    const auto *path = sqlite3_column_text(statement, 5);
    const ChartFolderStatisticsRow row{
        .sha256 = sha256 != nullptr
                      ? std::string_view(reinterpret_cast<const char *>(sha256),
                                         sqlite3_column_bytes(statement, 0))
                      : std::string_view{},
        .keyMode = sqlite3_column_int(statement, 1),
        .longNoteMode = sqlite3_column_int(statement, 2),
        .totalLongNotes = sqlite3_column_int(statement, 3),
        .totalBackSpinNotes = sqlite3_column_int(statement, 4),
#ifdef _WIN32
        .hasPath = path != nullptr && sqlite3_column_bytes(statement, 5) > 0,
#else
        .hasPath = path != nullptr && *path != '\0',
#endif
    };
    visitor(row);
    checkReadCancelled(stop);
  }
}

bool ChartRepository::Session::HasChartMetaMatchingKeyword(
    const std::string &keyword, std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  std::string sql = "SELECT 1 FROM chart_meta cm WHERE 1 = 1";
  appendKeywordFilter(sql, "cm", keyword);
  sql += " LIMIT 1";
  SelectorReadQuery probe(database, {.keyword = keyword}, sql, stop, false);
  return probe.next();
}

void ChartRepository::Session::VisitChartMetaSelection(
    const std::filesystem::path &recursiveFolder,
    const std::function<void(const ChartMetaRecord &)> &visitor,
    std::stop_token stop, const std::string &keyword) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  ChartMetaQuery filter;
  if (!recursiveFolder.empty() || keyword.empty()) filter.recursiveFolder = recursiveFolder;
  std::string query =
      "SELECT cm.path, cm.md5, cm.sha256, cm.title, cm.artist, "
      "cm.difficulty, cm.level, cm.keys, cm.bmson_mode_hint, cm.total_notes, "
      "cm.total_scratch_notes, cm.total_backspin_notes, cm.total_long_notes, "
      "cm.ln_mode, cm.min_bpm, cm.max_bpm, cm.length, "
      "cm.has_scroll_change, cm.has_bpm_stop, ";
  query += songReviewFavoriteColumnExpr("cm");
  query += " FROM chart_meta cm WHERE 1 = 1";
  appendKeywordFilter(query, "cm", keyword);
  appendExactFolderFilter(query, "cm", filter);
  appendChartMetaOrderBy(query, filter, "cm");
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  int bindIndex = 1;
  if (!keyword.empty()) bindSqliteText(statement, bindIndex++, "%" + keyword + "%");
  bindExactFolderFilter(statement, bindIndex, filter);
  while (true) {
    checkReadCancelled(stop);
    const int status = sqlite3_step(statement);
    checkReadCancelled(stop);
    if (status == SQLITE_DONE) break;
    if (status != SQLITE_ROW) throw std::runtime_error(sqlite3_errmsg(database));
    ChartMetaRecord record;
    int column = 0;
    record.meta.BmsPath = std::filesystem::path(readPath(statement, column++));
    if (!record.meta.BmsPath.empty()) {
      chart_storage_identity::ToAbsolutePath(record.meta.BmsPath);
    }
    record.meta.MD5 = columnString(statement, column++);
    record.meta.SHA256 = columnString(statement, column++);
    record.meta.Title = columnString(statement, column++);
    record.meta.Artist = columnString(statement, column++);
    record.meta.Difficulty = sqlite3_column_int(statement, column++);
    record.meta.PlayLevel = sqlite3_column_double(statement, column++);
    record.meta.KeyMode = sqlite3_column_int(statement, column++);
    record.meta.IsDP = record.meta.KeyMode == 10 || record.meta.KeyMode == 14 ||
                       record.meta.KeyMode == 48;
    const auto modeHint = columnString(statement, column++);
    if (!modeHint.empty()) record.meta.Values["bmson.mode_hint"] = modeHint;
    record.meta.TotalNotes = sqlite3_column_int(statement, column++);
    record.meta.TotalScratchNotes = sqlite3_column_int(statement, column++);
    record.meta.TotalBackSpinNotes = sqlite3_column_int(statement, column++);
    record.meta.TotalLongNotes = sqlite3_column_int(statement, column++);
    record.meta.LnMode = sqlite3_column_int(statement, column++);
    record.meta.MinBpm = sqlite3_column_double(statement, column++);
    record.meta.MaxBpm = sqlite3_column_double(statement, column++);
    record.meta.PlayLength = sqlite3_column_int64(statement, column++);
    record.hasScrollChange = sqlite3_column_int(statement, column++) != 0;
    record.hasBpmStop = sqlite3_column_int(statement, column++) != 0;
    record.songReviewFavorite = sqlite3_column_int(statement, column++);
    visitor(record);
  }
}

bool ChartRepository::Session::HasChartMetaForFolderOrParentFolder(
    const std::filesystem::path &folder, std::stop_token stop) {
  auto *database = impl_->database();
  ScopedReadCancellation cancellation(database, stop);
  ChartMetaQuery exactFilter;
  exactFilter.exactFolder = folder;
  ChartMetaQuery parentFilter;
  parentFilter.parentFolder = folder;
  std::string query = "SELECT 1 FROM chart_meta cm WHERE 1 = 1";
  appendExactFolderFilter(query, "cm", exactFilter, true);
  query += " UNION ALL SELECT 1 FROM chart_meta cm WHERE 1 = 1";
  appendExactFolderFilter(query, "cm", parentFilter);
  query += " LIMIT 1";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  int bindIndex = 1;
  bindExactFolderFilter(statement, bindIndex, exactFilter);
  bindExactFolderFilter(statement, bindIndex, parentFilter);
  checkReadCancelled(stop);
  const int status = sqlite3_step(statement);
  checkReadCancelled(stop);
  if (status != SQLITE_ROW && status != SQLITE_DONE) {
    throw std::runtime_error(sqlite3_errmsg(database));
  }
  return status == SQLITE_ROW;
}

bool ChartRepository::Session::HasChartMetaForParentFolder(
    const std::filesystem::path &folder, std::stop_token stop) {
  ScopedReadCancellation cancellation(impl_->database(), stop);
  ChartMetaQuery filter;
  filter.parentFolder = folder;
  std::string query = "SELECT 1 FROM chart_meta cm WHERE 1 = 1";
  appendExactFolderFilter(query, "cm", filter);
  query += " LIMIT 1";
  SqliteStatementHandle statement;
  if (prepareSqliteStatement(impl_->database(), query, statement) != SQLITE_OK) {
    throw std::runtime_error(sqlite3_errmsg(impl_->database()));
  }
  int bindIndex = 1;
  bindExactFolderFilter(statement, bindIndex, filter);
  checkReadCancelled(stop);
  const int status = sqlite3_step(statement);
  checkReadCancelled(stop);
  if (status != SQLITE_ROW && status != SQLITE_DONE) {
    throw std::runtime_error(sqlite3_errmsg(impl_->database()));
  }
  return status == SQLITE_ROW;
}

ChartMetaPathBatchReadOutcome ChartRepository::Session::SelectChartMetaByPaths(
    std::span<const std::filesystem::path> paths, std::stop_token stop) {
  checkReadCancelled(stop);
  auto result = chart_repository_detail::SelectChartMetaByPaths(
      impl_->database(), paths, stop);
  checkReadCancelled(stop);
  return result;
}

std::vector<bms_parser::ChartMeta>
ChartRepository::Session::SelectChartMetaByHash(const std::string &sha256,
                                                 const std::string &md5,
                                                 std::stop_token stop) {
  ScopedReadCancellation cancellation(impl_->database(), stop);
  auto result = chart_repository_detail::SelectChartMetaByHash(
      impl_->database(), sha256, md5, stop);
  checkReadCancelled(stop);
  if (stop.stop_possible()) {
    const int status = sqlite3_errcode(impl_->database());
    if (status != SQLITE_OK && status != SQLITE_DONE && status != SQLITE_ROW) {
      throw std::runtime_error(sqlite3_errmsg(impl_->database()));
    }
  }
  return result;
}

int ChartRepository::Session::CountChartMeta(const ChartMetaQuery &query) {
  std::optional<ScoreRepository::PreparedScoreQueryDatabase> prepared;
  if (chartMetaQueryNeedsScoreCache(query)) {
    prepared.emplace(impl_->scoreRepository(), *this);
    if (const auto &error = prepared->error()) {
      SDL_Log("SQL error while preparing score query database: %s",
              error->c_str());
      return 0;
    }
  }
  return countChartMeta(impl_->database(), query);
}

int ChartRepository::Session::FindChartMetaIndex(
    const ChartMetaQuery &query, const std::filesystem::path &path) {
  std::optional<ScoreRepository::PreparedScoreQueryDatabase> prepared;
  if (chartMetaQueryNeedsScoreCache(query)) {
    prepared.emplace(impl_->scoreRepository(), *this);
    if (const auto &error = prepared->error()) {
      SDL_Log("SQL error while preparing score query database: %s",
              error->c_str());
      return -1;
    }
  }
  return findChartMetaIndex(impl_->database(), query, path);
}

int ChartRepository::Session::FindDifficultyEntryIndex(
    const ChartMetaQuery &query, const std::string &hash) {
  if (query.solidArchivesOnly || (!chartMetaQueryUsesDifficultyEntries(query) &&
      !chartMetaQueryUsesCourseEntries(query)) ||
      (!canonical_digest::isCanonicalLowerHex(hash, 64) &&
       !canonical_digest::isCanonicalLowerHex(hash, 32))) return -1;
  std::optional<ScoreRepository::PreparedScoreQueryDatabase> prepared;
  if (chartMetaQueryNeedsScoreCache(query)) {
    prepared.emplace(impl_->scoreRepository(), *this);
    if (const auto &error = prepared->error()) {
      SDL_Log("SQL error while preparing score query database: %s",
              error->c_str());
      return -1;
    }
  }
  return findChartMetaIndex(impl_->database(), query, {}, hash);
}
std::string ChartRepository::Session::DifficultyTableLabelsForChart(
    const bms_parser::ChartMeta &meta) {
  return difficultyTableLabelsForChart(
      impl_->database(), meta);
}
void ChartRepository::Session::PopulateDifficultyTableLabels(
    std::span<ChartMetaRecord> records, const DifficultyMatch &visit) {
  for (auto &record : records) record.difficultyTableLabels.clear();
  if (!populateDifficultyTableLabels(impl_->database(), records, {}, visit))
    throw std::runtime_error("Could not load difficulty table labels.");
}

namespace {
void selectAllChartMeta(
    sqlite3 *db, std::vector<bms_parser::ChartMeta> &chartMetas) {
  std::string query = "SELECT ";
  query += kChartMetaSelectColumns;
  query += " FROM chart_meta cm ORDER BY cm.title";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "getting all charts",
                                    logSqlErrorText)) {
    return;
  }

  // reserve space for the result
  chartMetas.reserve(sqlite3_column_count(stmt));

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    chartMetas.push_back(std::move(readChartMeta(stmt)));
  }
}

void selectFavoriteMusicTracks(
    sqlite3 *db, std::vector<MusicTrackRecord> &tracks) {
  if (db == nullptr) {
    return;
  }

  std::string representativeOrder =
      "choice.favorite_added_at DESC, ";
  representativeOrder += chartArtworkOrderBy("choice");
  representativeOrder +=
      ", choice.identity_rank, choice.total_notes DESC, choice.length DESC, ";
  representativeOrder += chartSourceOrderBy("choice");
  representativeOrder += ", choice.title COLLATE NOCASE, choice.path";

  std::string query = "WITH candidates AS (";
  query += chartFavoriteChartCandidateQuery();
  query += "), preferred_candidates AS (SELECT * FROM candidates pc WHERE ";
  query += preferredChartPredicate("pc");
  query +=
      "), favorite_choices AS (SELECT pc.favorite_identity_key, "
      "COUNT(*) AS music_chart_count, "
      "(SELECT choice.path FROM preferred_candidates choice WHERE "
      "choice.favorite_identity_key = pc.favorite_identity_key ORDER BY ";
  query += representativeOrder;
  query +=
      " LIMIT 1) AS representative_path FROM preferred_candidates pc "
      "GROUP BY pc.favorite_identity_key) SELECT ";
  query += kChartMetaSelectColumns;
  query +=
      ", favorite_choices.music_chart_count FROM preferred_candidates cm "
      "JOIN favorite_choices ON favorite_choices.favorite_identity_key = "
      "cm.favorite_identity_key AND favorite_choices.representative_path = "
      "cm.path ORDER BY cm.favorite_added_at DESC, "
      "cm.title COLLATE NOCASE, cm.path";

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "selecting favorite music tracks",
                                    logSqlErrorText)) {
    return;
  }

  while (sqlite3_step(stmt) == SQLITE_ROW) {
    MusicTrackRecord record;
    record.representativeChart = readChartMeta(stmt);
    record.chartCount =
        std::max(1, sqlite3_column_int(stmt, kChartMetaColumnCount));
    record.useChartPathIdentity = true;
    tracks.push_back(std::move(record));
  }
}

int countFavoriteCharts(sqlite3 *db) {
  if (db == nullptr) {
    return 0;
  }

  std::string query = "SELECT COUNT(*) FROM chart_meta cm WHERE ";
  query += chartFavoriteIndexedPredicate("cm");
  query += " AND ";
  query += preferredChartPredicate("cm");

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "counting favorite charts",
                                    logSqlErrorText)) {
    return 0;
  }
  int count = 0;
  if (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    count = sqlite3_column_int(stmt.get(), 0);
  }
  return count;
}

bool setFavorite(sqlite3 *db,
                                const bms_parser::ChartMeta &chartMeta,
                                bool favorite) {
  if (db == nullptr) {
    return false;
  }

  const ChartFavoriteIdentity identity = chartFavoriteIdentityFor(chartMeta);
  if (identity.chartPath.empty()) {
    return false;
  }

  std::string transactionError;
  SqliteTransactionHandle transaction(db, "BEGIN", transactionError);
  if (!transaction.active()) {
    logSqlErrorText("starting chart favorite update", transactionError);
    return false;
  }

  bool chartFavoriteChanged = false;

  if (!favorite) {
    const std::string query =
        "DELETE FROM chart_favorites WHERE " + chartFavoriteDeletePredicate();
    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "preparing chart favorite delete",
                                      logSqlErrorText)) {
      return false;
    }
    bindChartFavoriteDeleteIdentity(stmt.get(), identity);
    const int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
      logSqlError("deleting chart favorite", db);
      return false;
    }
    chartFavoriteChanged = sqlite3_changes(db) > 0;
  } else {
    const char *query =
        "INSERT INTO chart_favorites "
        "(chart_path, chart_md5, chart_sha256, added_at) "
        "VALUES (?1, ?2, ?3, CURRENT_TIMESTAMP) "
        "ON CONFLICT(chart_path) DO UPDATE SET "
        "chart_md5 = excluded.chart_md5,"
        "chart_sha256 = excluded.chart_sha256,"
        "added_at = CURRENT_TIMESTAMP";
    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "preparing chart favorite insert",
                                      logSqlErrorText)) {
      return false;
    }
    bindSqliteText(stmt, 1, identity.chartPath);
    bindSqliteText(stmt, 2, identity.md5);
    bindSqliteText(stmt, 3, identity.sha256);
    const int rc = sqlite3_step(stmt);
    if (rc != SQLITE_DONE) {
      logSqlError("saving chart favorite", db);
      return false;
    }
    chartFavoriteChanged = sqlite3_changes(db) > 0;
  }

  bool reviewChanged = false;
  if (!updateSongReviewChartFavorite(db, identity.sha256, favorite,
                                     reviewChanged)) {
    return false;
  }
  if (!transaction.commit(transactionError)) {
    logSqlErrorText("committing chart favorite update", transactionError);
    return false;
  }
  if (chartFavoriteChanged || reviewChanged) {
    bumpLibraryRevision();
  }
  return true;
}

bool setSongReviewFavorite(sqlite3 *db, std::string_view sha256,
                           int favorite) {
  if (db == nullptr) return false;
  if (sha256.empty()) return true;
  const char *query =
      "INSERT INTO review(sha256, favorite) VALUES(?1, ?2) "
      "ON CONFLICT(sha256) DO UPDATE SET favorite=excluded.favorite";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(db, query, statement,
                                    "preparing SongReview favorite update",
                                    logSqlErrorText) ||
      !bindSqliteText(statement.get(), 1, std::string(sha256)) ||
      sqlite3_bind_int(statement.get(), 2, favorite) != SQLITE_OK) {
    return false;
  }
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("updating SongReview favorite", db);
    return false;
  }
  if (sqlite3_changes(db) > 0) bumpLibraryRevision();
  return true;
}

int countAllChartMeta(sqlite3 *db) {
  auto query = "SELECT COUNT(*) FROM chart_meta";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "counting charts",
                                    logSqlErrorText)) {
    return 0;
  }
  int count = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    count = sqlite3_column_int(stmt, 0);
  }
  return count;
}

int countSolidArchives(sqlite3 *db) {
  auto query = "SELECT COUNT(*) FROM solid_archives";
  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "counting solid archives",
                                    logSqlErrorText)) {
    return 0;
  }
  int count = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    count = sqlite3_column_int(stmt, 0);
  }
  return count;
}

template <typename Visit>
bool visitCourseStages(sqlite3 *db, const ChartMetaQuery &chartQuery,
                       std::stop_token stop, Visit visit) {
  std::string query = "SELECT ";
  query += kDifficultyCourseEntrySelectColumns;
  query += ", ";
  query += chartFavoriteColumnExpr("cm");
  query += ", ";
  query += songReviewFavoriteColumnExpr("cm");
  query += ", COALESCE(dce.url, ''), COALESCE(dce.url_diff, ''), "
           "dce.org_md5, dce.course_id";
  query += " FROM difficulty_course_entries dce "
           "JOIN difficulty_courses dc ON dc.id = dce.course_id "
           "JOIN difficulty_tables dt ON dt.id = dc.table_id "
           "LEFT JOIN difficulty_table_entries dte ON dte.id = ";
  query += matchedDifficultyEntryIdSubquery();
  query += " LEFT JOIN chart_meta cm ON cm.path = ";
  query += matchedChartPathSubquery("dce", true);
  query += " ";
  appendDifficultyCourseEntryFilters(query, chartQuery);

  appendDifficultyCourseEntryOrderBy(query, chartQuery);
  if (chartQuery.limit > 0) {
    query += " LIMIT @limit OFFSET @offset";
  }

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "querying course entries",
                                    logSqlErrorText)) {
    return false;
  }

  int bindIndex = 1;
  bindDifficultyCourseEntryFilterParameters(stmt, bindIndex, chartQuery);
  if (chartQuery.limit > 0) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.limit);
    sqlite3_bind_int(stmt, bindIndex++, std::max(0, chartQuery.offset));
  }

  const int courseColumn = sqlite3_column_count(stmt.get()) - 1;
  int result = SQLITE_OK;
  while ((result = sqlite3_step(stmt.get())) == SQLITE_ROW) {
    checkReadCancelled(stop);
    visit(sqlite3_column_int(stmt.get(), courseColumn), readChartMetaRecord(stmt));
  }
  checkReadCancelled(stop);
  return result == SQLITE_DONE;
}
} // namespace

std::map<int, std::vector<ChartMetaRecord>>
ChartRepository::Session::SelectDifficultyCourseStages(
    int tableId, int selectedLongNoteMode) {
  std::map<int, std::vector<ChartMetaRecord>> stages;
  ChartMetaQuery query{.courseTableId = tableId,
                       .selectedLongNoteMode = selectedLongNoteMode};
  if (tableId <= 0 || !visitCourseStages(
          impl_->database(), query, {}, [&](int id, ChartMetaRecord stage) {
            stages[id].push_back(std::move(stage));
          })) {
    // A partial course must not become playable after a failed read.
    return {};
  }
  return stages;
}

namespace {
void queryChartMeta(
    sqlite3 *db, const ChartMetaQuery &chartQuery,
    std::vector<ChartMetaRecord> &chartMetas, std::stop_token stop) {
  if (db == nullptr) {
    return;
  }
  if (chartQuery.solidArchivesOnly) {
    std::string query = "SELECT ";
    query += kSolidArchiveSelectColumns;
    query += " FROM solid_archives sa WHERE 1 = 1";
    if (!chartQuery.keyword.empty()) {
      query += " AND (sa.name LIKE @text OR sa.path LIKE @text)";
    }
    query += " ORDER BY sa.name COLLATE NOCASE, sa.path";
    if (chartQuery.limit > 0) {
      query += " LIMIT @limit OFFSET @offset";
    }

    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "querying solid archives",
                                      logSqlErrorText)) {
      return;
    }

    int bindIndex = 1;
    if (!chartQuery.keyword.empty()) {
      bindSqliteText(stmt, bindIndex++, "%" + chartQuery.keyword + "%");
    }
    if (chartQuery.limit > 0) {
      sqlite3_bind_int(stmt, bindIndex++, chartQuery.limit);
      sqlite3_bind_int(stmt, bindIndex++, std::max(0, chartQuery.offset));
    }

    while (stepReadRow(db, stmt, stop)) {
      int idx = 0;
      ChartMetaRecord record;
      std::filesystem::path path(readPath(stmt, idx++));
      if (!path.empty()) {
        chart_storage_identity::ToAbsolutePath(path);
      }
      record.meta.BmsPath = path;
      record.meta.Folder = path.parent_path();
      record.meta.Title = columnString(stmt, idx++);
      record.meta.Artist = "Solid archive skipped";
      record.archiveSize = static_cast<std::uint64_t>(
          std::max<sqlite3_int64>(0, sqlite3_column_int64(stmt, idx++)));
      record.archiveUncompressedSize = static_cast<std::uint64_t>(
          std::max<sqlite3_int64>(0, sqlite3_column_int64(stmt, idx++)));
      record.archiveFileCount = sqlite3_column_int(stmt, idx++);
      record.difficultyTableLabels = "Unzip required";
      record.solidArchive = true;
      chartMetas.push_back(std::move(record));
    }
    return;
  }

  if (chartMetaQueryUsesDifficultyEntries(chartQuery)) {
    std::string query = "SELECT ";
    query += kDifficultyEntrySelectColumns;
    query += ", ";
    query += chartFavoriteColumnExpr("cm");
    query += ", ";
    query += songReviewFavoriteColumnExpr("cm");
    query += ", COALESCE(dte.url, ''), COALESCE(dte.url_diff, ''), "
             "dte.org_md5";
    query += " FROM difficulty_table_entries dte "
             "JOIN difficulty_tables dt ON dt.id = dte.table_id "
             "LEFT JOIN chart_meta cm ON cm.path = ";
    query += matchedChartPathSubquery("dte", true);
    query += " ";
    appendDifficultyEntryFilters(query, chartQuery);

    appendDifficultyEntryOrderBy(query, chartQuery);
    if (chartQuery.limit > 0) {
      query += " LIMIT @limit OFFSET @offset";
    }

    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "querying difficulty entries",
                                      logSqlErrorText)) {
      return;
    }

    int bindIndex = 1;
    bindDifficultyEntryFilterParameters(stmt, bindIndex, chartQuery);
    if (chartQuery.limit > 0) {
      sqlite3_bind_int(stmt, bindIndex++, chartQuery.limit);
      sqlite3_bind_int(stmt, bindIndex++, std::max(0, chartQuery.offset));
    }

    while (stepReadRow(db, stmt, stop)) {
      chartMetas.push_back(std::move(readChartMetaRecord(stmt)));
    }
    return;
  }

  if (chartMetaQueryUsesCourseEntries(chartQuery)) {
    const auto first = chartMetas.size();
    if (!visitCourseStages(db, chartQuery, stop, [&](int, ChartMetaRecord stage) {
          chartMetas.push_back(std::move(stage));
        })) {
      chartMetas.resize(first);
    }
    return;
  }

  std::string query = "SELECT ";
  query += kChartMetaSelectColumns;
  query += ", '', 0, ";
  query += chartFavoriteColumnExpr("cm");
  query += ", ";
  query += songReviewFavoriteColumnExpr("cm");
  query += ", '', '', NULL";
  query += " FROM chart_meta cm WHERE 1 = 1";
  appendChartMetaFilters(query, chartQuery);
  appendChartMetaOrderBy(query, chartQuery, "cm");
  if (chartQuery.limit > 0) {
    query += " LIMIT @limit OFFSET @offset";
  }

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "querying charts",
                                    logSqlErrorText)) {
    return;
  }

  int bindIndex = 1;
  bindChartMetaFilterParameters(stmt, bindIndex, chartQuery);
  if (chartQuery.limit > 0) {
    sqlite3_bind_int(stmt, bindIndex++, chartQuery.limit);
    sqlite3_bind_int(stmt, bindIndex++, std::max(0, chartQuery.offset));
  }

  const auto first = chartMetas.size();
  while (stepReadRow(db, stmt, stop)) {
    chartMetas.push_back(readChartMetaRecord(stmt));
  }
  checkReadCancelled(stop);
  if (!chartQuery.rawSongData) {
    populateDifficultyTableLabels(db, std::span(chartMetas).subspan(first), stop);
  }
}

int countChartMeta(sqlite3 *db,
                                    const ChartMetaQuery &chartQuery) {
  if (db == nullptr) {
    return 0;
  }
  if (chartQuery.solidArchivesOnly) {
    std::string query = "SELECT COUNT(*) FROM solid_archives sa WHERE 1 = 1";
    if (!chartQuery.keyword.empty()) {
      query += " AND (sa.name LIKE @text OR sa.path LIKE @text)";
    }
    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "counting solid archives",
                                      logSqlErrorText)) {
      return 0;
    }
    if (!chartQuery.keyword.empty()) {
      bindSqliteText(stmt, 1, "%" + chartQuery.keyword + "%");
    }
    int count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      count = sqlite3_column_int(stmt, 0);
    }
    return count;
  }

  if (chartMetaQueryUsesDifficultyEntries(chartQuery)) {
    std::string query = "SELECT COUNT(*) FROM difficulty_table_entries dte "
                        "JOIN difficulty_tables dt ON dt.id = dte.table_id ";
    if (chartMetaQueryNeedsChartJoinForDifficultyEntries(chartQuery)) {
      query += "LEFT JOIN chart_meta cm ON cm.path = ";
      query += matchedChartPathSubquery("dte", true);
      query += " ";
    }
    appendDifficultyEntryFilters(query, chartQuery);

    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "counting difficulty entries",
                                      logSqlErrorText)) {
      return 0;
    }

    int bindIndex = 1;
    bindDifficultyEntryFilterParameters(stmt, bindIndex, chartQuery);

    int count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      count = sqlite3_column_int(stmt, 0);
    }
    return count;
  }

  if (chartMetaQueryUsesCourseEntries(chartQuery)) {
    const bool needsDifficultyEntryJoin = !chartQuery.keyword.empty();
    std::string query =
        "SELECT COUNT(*) FROM difficulty_course_entries dce "
        "JOIN difficulty_courses dc ON dc.id = dce.course_id ";
    if (needsDifficultyEntryJoin) {
      query += "LEFT JOIN difficulty_table_entries dte ON dte.id = ";
      query += matchedDifficultyEntryIdSubquery();
      query += " ";
    }
    if (chartMetaQueryNeedsChartJoinForCourseEntries(chartQuery)) {
      query += "LEFT JOIN chart_meta cm ON cm.path = ";
      query += matchedChartPathSubquery("dce", true);
      query += " ";
    }
    appendDifficultyCourseEntryFilters(query, chartQuery);

    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt,
                                      "counting course entries",
                                      logSqlErrorText)) {
      return 0;
    }

    int bindIndex = 1;
    bindDifficultyCourseEntryFilterParameters(stmt, bindIndex, chartQuery);

    int count = 0;
    if (sqlite3_step(stmt) == SQLITE_ROW) {
      count = sqlite3_column_int(stmt, 0);
    }
    return count;
  }

  std::string query = "SELECT COUNT(*) FROM chart_meta cm WHERE 1 = 1";
  appendChartMetaFilters(query, chartQuery);

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt, "counting charts",
                                    logSqlErrorText)) {
    return 0;
  }

  int bindIndex = 1;
  bindChartMetaFilterParameters(stmt, bindIndex, chartQuery);

  int count = 0;
  if (sqlite3_step(stmt) == SQLITE_ROW) {
    count = sqlite3_column_int(stmt, 0);
  }
  return count;
}

int findChartMetaIndex(sqlite3 *db,
                       const ChartMetaQuery &chartQuery,
                       const std::filesystem::path &path,
                       const std::string &entryHash) {
  if (db == nullptr || (entryHash.empty() && path.empty())) {
    return -1;
  }

  const std::string targetPath = path.empty() ? "" : chart_storage_identity::StoredPathText(path);
  if (entryHash.empty() && targetPath.empty()) {
    return -1;
  }

  if (!entryHash.empty() || chartQuery.sortCriterion != ChartRecordSortCriterion::Default) {
    // Use the list's exact filters and tie breakers without hydrating full rows.
    // Pagination never changes the index within the complete filtered list.
    const bool table = chartMetaQueryUsesDifficultyEntries(chartQuery);
    const bool course = chartMetaQueryUsesCourseEntries(chartQuery);
    std::string query = "SELECT COALESCE(cm.path, '')";
    if (!entryHash.empty()) {
      // Missing entries have no path. Once installed, require the actual
      // local chart to match the same digest, even if the title has changed.
      const std::string column = entryHash.size() == 64 ? "sha256" : "md5";
      query = "SELECT CASE WHEN cm.path IS NOT NULL THEN cm." + column + " ELSE ";
      if (course) query += "COALESCE(NULLIF(dce." + column + ", ''), dte." + column + ")";
      else query += "dte." + column;
      query += " END = @entry_hash";
    }
    if (chartQuery.solidArchivesOnly) {
      query = "SELECT sa.path FROM solid_archives sa WHERE 1 = 1";
      if (!chartQuery.keyword.empty()) {
        query += " AND (sa.name LIKE @text OR sa.path LIKE @text)";
      }
      query += " ORDER BY sa.name COLLATE NOCASE, sa.path";
    } else if (table) {
      query += " FROM difficulty_table_entries dte "
               "JOIN difficulty_tables dt ON dt.id = dte.table_id "
               "LEFT JOIN chart_meta cm ON cm.path = ";
      query += matchedChartPathSubquery("dte", true) + " ";
      appendDifficultyEntryFilters(query, chartQuery);
      appendDifficultyEntryOrderBy(query, chartQuery);
    } else if (course) {
      query += " FROM difficulty_course_entries dce "
               "JOIN difficulty_courses dc ON dc.id = dce.course_id "
               "JOIN difficulty_tables dt ON dt.id = dc.table_id "
               "LEFT JOIN difficulty_table_entries dte ON dte.id = ";
      query += matchedDifficultyEntryIdSubquery();
      query += " LEFT JOIN chart_meta cm ON cm.path = ";
      query += matchedChartPathSubquery("dce", true) + " ";
      appendDifficultyCourseEntryFilters(query, chartQuery);
      appendDifficultyCourseEntryOrderBy(query, chartQuery);
    } else {
      query += " FROM chart_meta cm WHERE 1 = 1";
      appendChartMetaFilters(query, chartQuery);
      appendChartMetaOrderBy(query, chartQuery, "cm");
    }
    SqliteStatementHandle stmt;
    if (!prepareSqliteStatementLogged(db, query, stmt, "finding chart index",
                                      logSqlErrorText)) return -1;
    int bindIndex = 1;
    if (!entryHash.empty() && !bindSqliteText(stmt, bindIndex++, entryHash)) return -1;
    if (chartQuery.solidArchivesOnly) {
      if (!chartQuery.keyword.empty()) bindSqliteText(stmt, bindIndex++, "%" + chartQuery.keyword + "%");
    } else if (table) bindDifficultyEntryFilterParameters(stmt, bindIndex, chartQuery);
    else if (course) bindDifficultyCourseEntryFilterParameters(stmt, bindIndex, chartQuery);
    else bindChartMetaFilterParameters(stmt, bindIndex, chartQuery);
    int index = 0;
    for (; sqlite3_step(stmt) == SQLITE_ROW; ++index) {
      if (!entryHash.empty()) {
        if (sqlite3_column_int(stmt, 0)) return index;
        continue;
      }
      std::filesystem::path rowPath(readPath(stmt, 0));
      if (!rowPath.empty()) chart_storage_identity::ToAbsolutePath(rowPath);
      if (chart_storage_identity::StoredPathText(rowPath) == targetPath) return index;
    }
    return -1;
  }

  std::string query;
  if (chartQuery.solidArchivesOnly) {
    query =
        "WITH target AS (SELECT sa.name AS target_name, "
        "sa.path AS target_path FROM solid_archives sa WHERE 1 = 1";
    if (!chartQuery.keyword.empty()) {
      query += " AND (sa.name LIKE @text OR sa.path LIKE @text)";
    }
    query +=
        " AND sa.path = @target_path) "
        "SELECT CASE WHEN NOT EXISTS (SELECT 1 FROM target) THEN -1 ELSE "
        "(SELECT COUNT(*) FROM solid_archives sa, target WHERE 1 = 1";
    if (!chartQuery.keyword.empty()) {
      query += " AND (sa.name LIKE @text OR sa.path LIKE @text)";
    }
    query +=
        " AND (sa.name COLLATE NOCASE < target.target_name COLLATE NOCASE "
        "OR (sa.name COLLATE NOCASE = target.target_name COLLATE NOCASE "
        "AND sa.path < target.target_path))) END";
  } else if (chartMetaQueryUsesDifficultyEntries(chartQuery)) {
    const std::string missingExpr =
        "CASE WHEN cm.path IS NULL THEN 1 ELSE 0 END";
    const std::string titleExpr =
        "COALESCE(NULLIF(cm.title, ''), dte.title, '')";
    auto appendDifficultyEntrySource = [&](std::string &targetQuery,
                                           bool includeTarget = false) {
      targetQuery += " FROM difficulty_table_entries dte "
                     "JOIN difficulty_tables dt ON dt.id = dte.table_id "
                     "LEFT JOIN chart_meta cm ON cm.path = ";
      targetQuery += matchedChartPathSubquery("dte", true);
      targetQuery += " ";
      if (includeTarget) {
        targetQuery += "CROSS JOIN target ";
      }
      appendDifficultyEntryFilters(targetQuery, chartQuery);
    };
    auto appendDifficultyEntryBeforeTarget = [&](std::string &targetQuery) {
      targetQuery += " AND ((";
      targetQuery += missingExpr;
      targetQuery += ") < target.target_missing OR ((";
      targetQuery += missingExpr;
      targetQuery += ") = target.target_missing AND dte.sort_order < "
                     "target.target_sort) OR ((";
      targetQuery += missingExpr;
      targetQuery += ") = target.target_missing AND dte.sort_order = "
                     "target.target_sort AND ";
      targetQuery += titleExpr;
      targetQuery += " COLLATE NOCASE < target.target_title COLLATE NOCASE) "
                     "OR ((";
      targetQuery += missingExpr;
      targetQuery += ") = target.target_missing AND dte.sort_order = "
                     "target.target_sort AND ";
      targetQuery += titleExpr;
      targetQuery += " COLLATE NOCASE = target.target_title COLLATE NOCASE "
                     "AND dte.id < target.target_id))";
    };

    query =
        "WITH target AS (SELECT ";
    query += missingExpr;
    query += " AS target_missing, dte.sort_order AS target_sort, ";
    query += titleExpr;
    query += " AS target_title, dte.id AS target_id";
    appendDifficultyEntrySource(query);
    query += " AND cm.path = @target_path ORDER BY ";
    query += missingExpr;
    query += ", dte.sort_order, ";
    query += titleExpr;
    query +=
        " COLLATE NOCASE, dte.id LIMIT 1) "
        "SELECT CASE WHEN NOT EXISTS (SELECT 1 FROM target) THEN -1 ELSE "
        "(SELECT COUNT(*)";
    appendDifficultyEntrySource(query, true);
    appendDifficultyEntryBeforeTarget(query);
    query += ") END";
  } else if (chartMetaQueryUsesCourseEntries(chartQuery)) {
    const std::string titleExpr =
        "COALESCE(NULLIF(cm.title, ''), dce.title, '')";
    auto appendCourseEntrySource = [&](std::string &targetQuery,
                                       bool includeTarget = false) {
      targetQuery +=
          " FROM difficulty_course_entries dce JOIN difficulty_courses dc "
          "ON dc.id = dce.course_id JOIN difficulty_tables dt ON dt.id = "
          "dc.table_id LEFT JOIN difficulty_table_entries dte ON dte.id = ";
      targetQuery += matchedDifficultyEntryIdSubquery();
      targetQuery += " LEFT JOIN chart_meta cm ON cm.path = ";
      targetQuery += matchedChartPathSubquery("dce", true);
      targetQuery += " ";
      if (includeTarget) {
        targetQuery += "CROSS JOIN target ";
      }
      appendDifficultyCourseEntryFilters(targetQuery, chartQuery);
    };
    auto appendCourseEntryBeforeTarget = [&](std::string &targetQuery) {
      targetQuery += " AND (dc.sort_order < target.target_course_sort OR "
                     "(dc.sort_order = target.target_course_sort AND "
                     "dce.sort_order < target.target_entry_sort) OR "
                     "(dc.sort_order = target.target_course_sort AND "
                     "dce.sort_order = target.target_entry_sort AND ";
      targetQuery += titleExpr;
      targetQuery += " COLLATE NOCASE < target.target_title COLLATE NOCASE) "
                     "OR (dc.sort_order = target.target_course_sort AND "
                     "dce.sort_order = target.target_entry_sort AND ";
      targetQuery += titleExpr;
      targetQuery += " COLLATE NOCASE = target.target_title COLLATE NOCASE "
                     "AND dce.id < target.target_id))";
    };

    query =
        "WITH target AS (SELECT dc.sort_order AS target_course_sort, "
        "dce.sort_order AS target_entry_sort, ";
    query += titleExpr;
    query += " AS target_title, dce.id AS target_id";
    appendCourseEntrySource(query);
    query += " AND cm.path = @target_path ORDER BY dc.sort_order, "
             "dce.sort_order, ";
    query += titleExpr;
    query +=
        " COLLATE NOCASE, dce.id LIMIT 1) "
        "SELECT CASE WHEN NOT EXISTS (SELECT 1 FROM target) THEN -1 ELSE "
        "(SELECT COUNT(*)";
    appendCourseEntrySource(query, true);
    appendCourseEntryBeforeTarget(query);
    query += ") END";
  } else {
    query =
        "WITH target AS (SELECT cm.title AS target_title, "
        "cm.path AS target_path FROM chart_meta cm WHERE 1 = 1";
    appendChartMetaFilters(query, chartQuery);
    query +=
        " AND cm.path = @target_path) "
        "SELECT CASE WHEN NOT EXISTS (SELECT 1 FROM target) THEN -1 ELSE "
        "(SELECT COUNT(*) FROM chart_meta cm, target WHERE 1 = 1";
    appendChartMetaFilters(query, chartQuery);
    query += " AND ";
    query += defaultChartMetaBeforeTargetPredicate("cm", "target");
    query += ") END";
  }

  SqliteStatementHandle stmt;
  if (!prepareSqliteStatementLogged(db, query, stmt,
                                    "finding chart index", logSqlErrorText)) {
    return -1;
  }

  int bindIndex = 1;
  if (chartQuery.solidArchivesOnly) {
    if (!chartQuery.keyword.empty()) {
      bindSqliteText(stmt, bindIndex++, "%" + chartQuery.keyword + "%");
    }
  } else if (chartMetaQueryUsesDifficultyEntries(chartQuery)) {
    bindDifficultyEntryFilterParameters(stmt, bindIndex, chartQuery);
  } else if (chartMetaQueryUsesCourseEntries(chartQuery)) {
    bindDifficultyCourseEntryFilterParameters(stmt, bindIndex, chartQuery);
  } else {
    bindChartMetaFilterParameters(stmt, bindIndex, chartQuery);
  }
  bindSqliteText(stmt, bindIndex++, targetPath);

  if (sqlite3_step(stmt) != SQLITE_ROW) {
    return -1;
  }
  return sqlite3_column_int(stmt, 0);
}

path_t readPath(sqlite3_stmt *stmt, int idx) {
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

bms_parser::ChartMeta readChartMeta(sqlite3_stmt *stmt) {
  const auto absolutePathFromColumn = [](sqlite3_stmt *row, int column) {
    std::filesystem::path path(readPath(row, column));
    if (!path.empty()) {
      chart_storage_identity::ToAbsolutePath(path);
    }
    return path;
  };
  const auto relativePathFromColumn = [](sqlite3_stmt *row, int column) {
    return std::filesystem::path(readPath(row, column));
  };
  return asobmshow::chart_sql::readChartMeta(stmt, absolutePathFromColumn,
                                             relativePathFromColumn);
}

ChartMetaRecord readChartMetaRecord(sqlite3_stmt *stmt) {
  ChartMetaRecord record;
  record.meta = readChartMeta(stmt);
  // ChartMeta consumes the first 29 source columns. The remaining shared
  // columns are SongData facts owned by the record wrapper.
  int idx = 29;
  if (sqlite3_column_count(stmt) > idx) {
    record.hasDocument = sqlite3_column_int(stmt, idx++) != 0;
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.hasBpmStop = sqlite3_column_int(stmt, idx++) != 0;
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.hasScrollChange = sqlite3_column_int(stmt, idx++) != 0;
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.addDateSeconds = sqlite3_column_int64(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.meta.TotalLandmineNotes = sqlite3_column_int(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.hasRandomSequence = sqlite3_column_int(stmt, idx++) != 0;
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.meta.MostPrevalentBpm = sqlite3_column_double(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.hasBga = sqlite3_column_int(stmt, idx++) != 0;
  }
  idx += 3; // RankType, TotalIsRelative and mode hint are consumed by the shared reader.
  if (sqlite3_column_count(stmt) > idx) {
    record.difficultyTableLabels = columnString(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.unavailable = sqlite3_column_int(stmt, idx++) != 0;
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.favorite = sqlite3_column_int(stmt, idx++) != 0;
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.songReviewFavorite = sqlite3_column_int(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.downloadUrl = columnString(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx) {
    record.appendDownloadUrl = columnString(stmt, idx++);
  }
  if (sqlite3_column_count(stmt) > idx &&
      sqlite3_column_type(stmt, idx) != SQLITE_NULL) {
    try {
      const auto value = nlohmann::json::parse(columnString(stmt, idx));
      if (value.is_array()) {
        record.originalMd5s = value.get<std::vector<std::string>>();
      } else {
        record.originalMd5s = std::vector<std::string>{};
      }
    } catch (...) {
      record.originalMd5s = std::vector<std::string>{};
    }
  }
  ++idx;
  return record;
}

std::string difficultyTableLabelsForChart(
    sqlite3 *db, const bms_parser::ChartMeta &meta) {
  if (!db || (meta.SHA256.empty() && meta.MD5.empty())) return {};
  ChartMetaRecord record;
  record.meta.SHA256 = meta.SHA256;
  record.meta.MD5 = meta.MD5;
  populateDifficultyTableLabels(db, std::span(&record, 1));
  return record.difficultyTableLabels;
}

} // namespace

ChartMetaPathBatchReadOutcome chart_repository_detail::SelectChartMetaByPaths(
    sqlite3 *database, std::span<const std::filesystem::path> paths,
    std::stop_token stop) {
  constexpr std::size_t kMaximumDistinctPaths = 16'384;
  constexpr std::size_t kPathsPerQuery = 256;
  ChartMetaPathBatchReadOutcome outcome;
  try {
    std::vector<std::string> normalizedPaths;
    normalizedPaths.reserve(paths.size());
    std::unordered_set<std::string> seenPaths;
    seenPaths.reserve(paths.size());
    for (const auto &path : paths) {
      checkReadCancelled(stop);
      const std::string normalized =
          chart_storage_identity::StoredPathText(path);
      if (normalized.empty() || !seenPaths.insert(normalized).second) {
        continue;
      }
      normalizedPaths.push_back(normalized);
      if (normalizedPaths.size() > kMaximumDistinctPaths) {
        outcome.status = ChartMetaPathBatchReadStatus::Invalid;
        outcome.diagnostic = "too many chart paths";
        return outcome;
      }
    }

    if (normalizedPaths.empty()) {
      outcome.status = ChartMetaPathBatchReadStatus::Loaded;
      return outcome;
    }

    std::string transactionError;
    SqliteTransactionHandle transaction(database, "BEGIN TRANSACTION",
                                        transactionError);
    if (!transaction.active()) {
      outcome.diagnostic = "could not begin chart metadata lookup: " +
                           transactionError;
      return outcome;
    }

    ScopedReadCancellation cancellation(database, stop);

    std::unordered_map<std::string, ChartMetaRecord> recordsByPath;
    recordsByPath.reserve(normalizedPaths.size());
    for (std::size_t first = 0; first < normalizedPaths.size();
         first += kPathsPerQuery) {
      const std::size_t count =
          std::min(kPathsPerQuery, normalizedPaths.size() - first);
      std::string query = "SELECT ";
      query += kChartMetaSelectColumns;
      query += ", ";
      query += "'', 0, ";
      query += chartFavoriteColumnExpr("cm");
      query += ", ";
      query += songReviewFavoriteColumnExpr("cm");
      query += ", '', '', NULL";
      query += " FROM chart_meta cm WHERE cm.path IN (";
      for (std::size_t index = 0; index < count; ++index) {
        query += index == 0 ? "?" : ",?";
      }
      query += ")";

      SqliteStatementHandle statement;
      if (prepareSqliteStatement(database, query, statement) != SQLITE_OK) {
        outcome.diagnostic = "could not prepare chart metadata lookup";
        return outcome;
      }
      for (std::size_t index = 0; index < count; ++index) {
        if (!bindSqliteText(statement.get(), static_cast<int>(index + 1),
                            normalizedPaths[first + index])) {
          outcome.diagnostic = "could not bind chart metadata lookup";
          return outcome;
        }
      }
      while (true) {
        checkReadCancelled(stop);
        const int stepResult = sqlite3_step(statement.get());
        if (stepResult == SQLITE_DONE) {
          break;
        }
        if (stepResult != SQLITE_ROW) {
          outcome.diagnostic = "could not read chart metadata lookup";
          return outcome;
        }
        ChartMetaRecord record = readChartMetaRecord(statement.get());
        recordsByPath.emplace(
            chart_storage_identity::StoredPathText(record.meta.BmsPath),
            std::move(record));
      }
    }

    if (!transaction.commit(transactionError)) {
      outcome.diagnostic = "could not complete chart metadata lookup: " +
                           transactionError;
      return outcome;
    }

    outcome.status = ChartMetaPathBatchReadStatus::Loaded;
    outcome.records.reserve(recordsByPath.size());
    for (const std::string &path : normalizedPaths) {
      checkReadCancelled(stop);
      auto found = recordsByPath.find(path);
      if (found == recordsByPath.end()) {
        ++outcome.missingPaths;
        continue;
      }
      outcome.records.push_back(std::move(found->second));
    }
  } catch (...) {
    outcome = {};
    outcome.diagnostic = "chart metadata lookup failed";
  }
  return outcome;
}

std::vector<bms_parser::ChartMeta>
chart_repository_detail::SelectChartMetaByHash(sqlite3 *database,
                                                const std::string &sha256,
                                                const std::string &md5,
                                                std::stop_token stop) {
  using asobmshow::bms_metadata::normalizedHash;
  const std::string normalizedSha256 = normalizedHash(sha256);
  const std::string normalizedMd5 = normalizedHash(md5);
  const bool useSha256 =
      canonical_digest::isCanonicalLowerHex(normalizedSha256, 64);
  const bool useMd5 = !useSha256 &&
                      canonical_digest::isCanonicalLowerHex(normalizedMd5, 32);
  if (database == nullptr || (!useSha256 && !useMd5)) {
    return {};
  }

  std::string query = "SELECT ";
  query += kChartMetaSelectColumns;
  query += useSha256 ? " FROM chart_meta cm WHERE cm.sha256 = ?"
                     : " FROM chart_meta cm WHERE cm.md5 = ?";
  query += " ORDER BY cm.path";

  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "selecting chart metadata by hash",
                                    logSqlErrorText) ||
      !bindSqliteText(statement.get(), 1,
                     useSha256 ? normalizedSha256 : normalizedMd5)) {
    return {};
  }

  std::vector<bms_parser::ChartMeta> matches;
  while (true) {
    checkReadCancelled(stop);
    const int stepResult = sqlite3_step(statement.get());
    if (stepResult == SQLITE_DONE) {
      break;
    }
    if (stepResult != SQLITE_ROW) {
      logSqlError("selecting chart metadata by hash", database);
      return {};
    }
    matches.push_back(readChartMeta(statement.get()));
  }
  return matches;
}

void chart_repository_detail::SelectAllChartMeta(
    sqlite3 *database, std::vector<bms_parser::ChartMeta> &chartMetas) {
  selectAllChartMeta(database, chartMetas);
}

std::uint64_t ChartRepository::GetLibraryRevision() const {
  return gLibraryRevision.load(std::memory_order_acquire);
}

ChartLibraryChanges ChartRepository::GetLibraryChangesSince(std::uint64_t revision) const {
  std::lock_guard lock(gLibraryChangesMutex);
  ChartLibraryChanges changes{.revision = gLibraryRevision.load(std::memory_order_relaxed),
      .unknown = revision < gLibraryUnknownRevision};
  if (!changes.unknown)
    for (const auto &[root, changed] : gLibraryChangedRoots)
      if (changed > revision) changes.roots.push_back(root);
  return changes;
}

void ChartRepository::NotifyStorageSourceRefresh(const std::vector<std::filesystem::path> &roots) {
  bumpLibraryRevision(roots);
}

#endif

namespace chart_repository_detail {
namespace {
using asobmshow::chart_sql::matchedChartPathSubquery;
using asobmshow::chart_sql::preferredChartPredicate;
using chart_library::FolderClearMarkCounts;

std::string_view columnText(sqlite3_stmt *stmt, int column) {
  return sqliteColumnTextView(stmt, column);
}

struct FolderClearAggregate {
  bool hasChart = false;
  int minimumClearRank = std::numeric_limits<int>::max();
  bool hasUnclearedChart = false;

  void addChart(int clearRank) {
    hasChart = true;
    if (clearRank == kNoClearTypeRank) {
      hasUnclearedChart = true;
      return;
    }
    minimumClearRank = worstClearLamp(minimumClearRank, clearRank);
  }

  [[nodiscard]] int clearRank() const {
    if (!hasChart || hasUnclearedChart ||
        minimumClearRank == std::numeric_limits<int>::max()) {
      return kNoClearTypeRank;
    }
    return minimumClearRank;
  }
};

void addClearMarkCount(FolderClearMarkCounts &counts,
                       const std::string &folderKey, int clearRank) {
  if (clearRank >= kNoClearTypeRank) {
    counts[folderKey][clearRank]++;
  }
}

using FolderClearAggregateByLongNoteMode =
    std::array<FolderClearAggregate, 4>;

void addFolderChartForAllLongNoteModes(
    std::unordered_map<std::string, FolderClearAggregateByLongNoteMode>
        &aggregates,
    const ScoreClearRankCache &scoreRanks, const std::string &folderKey,
    std::string_view sha256, int chartLongNoteMode, int totalLongNotes,
    int totalBackSpinNotes) {
  auto &aggregateByMode = aggregates[folderKey];
  for (int selectedLongNoteMode : long_note_mode::kPlayableValues) {
    auto &aggregate =
        aggregateByMode[static_cast<std::size_t>(selectedLongNoteMode)];
    if (aggregate.hasUnclearedChart) {
      continue;
    }
    const int longNoteMode = scoreLongNoteModeForClearLamp(
        chartLongNoteMode, totalLongNotes, totalBackSpinNotes,
        selectedLongNoteMode);
    aggregate.addChart(scoreRanks.bestRankForStoredKey(sha256, longNoteMode));
  }
}

void addClearMarkCountsForAllLongNoteModes(
    std::array<FolderClearMarkCounts, 4> &countsByMode,
    const ScoreClearRankCache &scoreRanks, const std::string &folderKey,
    std::string_view sha256, int chartLongNoteMode, int totalLongNotes,
    int totalBackSpinNotes) {
  for (int selectedLongNoteMode : long_note_mode::kPlayableValues) {
    const int longNoteMode = scoreLongNoteModeForClearLamp(
        chartLongNoteMode, totalLongNotes, totalBackSpinNotes,
        selectedLongNoteMode);
    const int clearRank =
        scoreRanks.bestRankForStoredKey(sha256, longNoteMode);
    addClearMarkCount(
        countsByMode[static_cast<std::size_t>(selectedLongNoteMode)], folderKey,
        clearRank);
  }
}
} // namespace

ScoreRankByLongNoteMode LoadFavoriteClearRanks(
    sqlite3 *db, const ScoreClearRankCache &scoreRanks) {
  // Start from favorites and probe chart indexes, instead of scanning the
  // entire library or reloading score history on a favorite toggle.
  const std::string prefix(asobmshow::chart_sql::kStoredDocumentsBmsPrefix);
  const std::array<std::string, 5> matches{
      "cf.chart_sha256 != '' AND cm.sha256 = cf.chart_sha256",
      "cf.chart_md5 != '' AND cm.md5 = cf.chart_md5",
      "cf.chart_path != '' AND cm.path = cf.chart_path",
      "cf.chart_path != '' AND cm.path = '" + prefix + "' || cf.chart_path",
      "cf.chart_path LIKE '" + prefix + "%' AND cm.path = "
          "substr(cf.chart_path, length('" + prefix + "') + 1)"};
  std::string query = "SELECT cm.sha256, cm.ln_mode, cm.total_long_notes, "
                      "cm.total_backspin_notes FROM chart_meta cm "
                      "WHERE cm.path IN (";
  for (std::size_t i = 0; i < matches.size(); ++i) {
    if (i > 0) query += " UNION ALL ";
    query += "SELECT cm.path FROM chart_favorites cf CROSS JOIN chart_meta cm "
             "WHERE " + matches[i];
  }
  query += ") AND " + preferredChartPredicate("cm");
  ScoreRankByLongNoteMode result;
  SqliteStatementHandle stmt;
  if (prepareSqliteStatement(db, query, stmt) != SQLITE_OK) {
    SDL_Log("SQL error while loading favorite clear ranks: %s", sqlite3_errmsg(db));
    return result;
  }
  std::unordered_map<std::string, FolderClearAggregateByLongNoteMode> aggregates;
  while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
    addFolderChartForAllLongNoteModes(
        aggregates, scoreRanks, "favorites", columnText(stmt.get(), 0),
        sqlite3_column_int(stmt.get(), 1), sqlite3_column_int(stmt.get(), 2),
        sqlite3_column_int(stmt.get(), 3));
  }
  const auto found = aggregates.find("favorites");
  if (found != aggregates.end()) {
    for (int mode : long_note_mode::kPlayableValues) {
      result.ranks[mode] = found->second[mode].clearRank();
    }
  }
  return result;
}

chart_library::FolderClearDataByLongNoteMode
LoadFolderClearDataByLongNoteMode(
    sqlite3 *db, const ScoreClearRankCache &projectedChartRanks,
    const ScoreClearRankCache &localCourseRanks) {
  chart_library::FolderClearDataByLongNoteMode data;
  std::unordered_map<std::string, FolderClearAggregateByLongNoteMode>
      aggregates;

  auto runQuery = [&](const std::string &query, const auto &handleRow) {
    SqliteStatementHandle stmt;
    if (prepareSqliteStatement(db, query, stmt) != SQLITE_OK) {
      SDL_Log("SQL error while loading folder clear data: %s",
              sqlite3_errmsg(db));
      return;
    }
    while (sqlite3_step(stmt.get()) == SQLITE_ROW) {
      handleRow(stmt.get());
    }
  };

  runQuery("SELECT cm.sha256, cm.ln_mode, "
           "cm.total_long_notes, cm.total_backspin_notes, " +
           asobmshow::chart_sql::chartFavoriteIndexedPredicate("cm") + " "
           "FROM chart_meta cm WHERE " +
               preferredChartPredicate("cm"),
           [&](sqlite3_stmt *row) {
             addFolderChartForAllLongNoteModes(
                 aggregates, projectedChartRanks, "all", columnText(row, 0),
                 sqlite3_column_int(row, 1), sqlite3_column_int(row, 2),
                 sqlite3_column_int(row, 3));
             addClearMarkCountsForAllLongNoteModes(
                 data.clearMarkCounts, projectedChartRanks, "all",
                 columnText(row, 0), sqlite3_column_int(row, 1),
                 sqlite3_column_int(row, 2), sqlite3_column_int(row, 3));
             if (sqlite3_column_int(row, 4)) {
               addFolderChartForAllLongNoteModes(
                   aggregates, projectedChartRanks, "favorites", columnText(row, 0),
                   sqlite3_column_int(row, 1), sqlite3_column_int(row, 2),
                   sqlite3_column_int(row, 3));
             }
           });

  int currentTableId = 0;
  std::string currentTableKey;
  std::string currentLevel;
  std::string currentLevelKey;
  runQuery(
      "SELECT dte.table_id, dte.level, "
      "COALESCE(NULLIF(dte.sha256, ''), cm.sha256, ''), "
      "COALESCE(cm.ln_mode, 0), COALESCE(cm.total_long_notes, 0), "
      "COALESCE(cm.total_backspin_notes, 0), cm.path "
      "FROM difficulty_table_entries dte "
      "LEFT JOIN chart_meta cm ON cm.path = " +
          matchedChartPathSubquery("dte") + " "
          "ORDER BY dte.table_id, dte.level",
      [&](sqlite3_stmt *row) {
        const int tableId = sqlite3_column_int(row, 0);
        const std::string_view level = columnText(row, 1);
        if (tableId != currentTableId) {
          currentTableId = tableId;
          currentTableKey = chart_library::folderKeyForTable(tableId);
          currentLevel.clear();
          currentLevelKey.clear();
        }
        if (currentLevelKey.empty() || level != std::string_view(currentLevel)) {
          currentLevel = std::string(level);
          currentLevelKey =
              chart_library::folderKeyForLevel(tableId, currentLevel);
        }

        if (sqlite3_column_type(row, 6) != SQLITE_NULL) {
          addFolderChartForAllLongNoteModes(
              aggregates, projectedChartRanks, currentTableKey,
              columnText(row, 2), sqlite3_column_int(row, 3),
              sqlite3_column_int(row, 4), sqlite3_column_int(row, 5));
          addFolderChartForAllLongNoteModes(
              aggregates, projectedChartRanks, currentLevelKey,
              columnText(row, 2), sqlite3_column_int(row, 3),
              sqlite3_column_int(row, 4), sqlite3_column_int(row, 5));
        }
        addClearMarkCountsForAllLongNoteModes(
            data.clearMarkCounts, projectedChartRanks, currentTableKey,
            columnText(row, 2), sqlite3_column_int(row, 3),
            sqlite3_column_int(row, 4), sqlite3_column_int(row, 5));
        addClearMarkCountsForAllLongNoteModes(
            data.clearMarkCounts, projectedChartRanks, currentLevelKey,
            columnText(row, 2), sqlite3_column_int(row, 3),
            sqlite3_column_int(row, 4), sqlite3_column_int(row, 5));
      });

  // A course lamp belongs to the course attempt, independently of the
  // candidate charts' individual results. Parent folders aggregate courses.
  runQuery(
      "SELECT id, table_id, group_name, COALESCE(course_key, '') "
      "FROM difficulty_courses",
      [&](sqlite3_stmt *row) {
        const int courseId = sqlite3_column_int(row, 0);
        const int tableId = sqlite3_column_int(row, 1);
        const std::string groupName(columnText(row, 2));
        const std::string_view courseKey = columnText(row, 3);
        const std::array<std::string, 4> folderKeys{
            "courses", chart_library::folderKeyForCourseTable(tableId),
            chart_library::folderKeyForCourseGroup(tableId, groupName),
            chart_library::folderKeyForCourse(courseId)};
        for (int selectedLongNoteMode : long_note_mode::kPlayableValues) {
          const int clearRank = localCourseRanks.bestCourseRankFor(
              courseKey, courseId, selectedLongNoteMode);
          for (const auto &folderKey : folderKeys) {
            aggregates[folderKey][static_cast<std::size_t>(selectedLongNoteMode)]
                .addChart(clearRank);
          }
        }
      });

  for (const auto &[key, aggregateByMode] : aggregates) {
    for (int selectedLongNoteMode : long_note_mode::kPlayableValues) {
      const int clearRank =
          aggregateByMode[static_cast<std::size_t>(selectedLongNoteMode)]
              .clearRank();
      if (clearRank >= kClearTypeFailedRank) {
        data.clearRanks[static_cast<std::size_t>(selectedLongNoteMode)][key] =
            clearRank;
      }
    }
  }

  return data;
}

} // namespace chart_repository_detail

#if defined(ASOBMASHOW_FOLDER_QUERY_ONLY)
namespace repository_test {

ScoreRankByLongNoteMode loadFavoriteClearRanks(
    sqlite3 *database, const ScoreClearRankCache &scoreRanks) {
  return chart_repository_detail::LoadFavoriteClearRanks(database, scoreRanks);
}

chart_library::FolderClearDataByLongNoteMode
loadFolderClearDataByLongNoteMode(
    sqlite3 *database, const ScoreClearRankCache &projectedChartRanks,
    const ScoreClearRankCache &localCourseRanks) {
  return chart_repository_detail::LoadFolderClearDataByLongNoteMode(
      database, projectedChartRanks, localCourseRanks);
}

} // namespace repository_test
#else
ScoreRankByLongNoteMode ChartRepository::Session::LoadFavoriteClearRanks(
    const ScoreClearRankCache &scoreRanks) {
  return chart_repository_detail::LoadFavoriteClearRanks(impl_->database(), scoreRanks);
}

chart_library::FolderClearDataByLongNoteMode
ChartRepository::Session::LoadFolderClearDataByLongNoteMode(
    const ScoreClearRankCache &projectedChartRanks,
    const ScoreClearRankCache &localCourseRanks) {
  return chart_repository_detail::LoadFolderClearDataByLongNoteMode(
      impl_->database(), projectedChartRanks, localCourseRanks);
}
#endif

namespace {
bool recommendationGoalsExist(sqlite3 *db) {
  SqliteStatementHandle query;
  if (prepareSqliteStatement(db, "SELECT 1 FROM score_db.sqlite_master WHERE type='table' AND name='chart_goals'", query) != SQLITE_OK)
    throw std::runtime_error(sqliteDatabaseError(db));
  const int rc = sqlite3_step(query);
  if (rc != SQLITE_ROW && rc != SQLITE_DONE) throw std::runtime_error(sqliteDatabaseError(db));
  return rc == SQLITE_ROW;
}
}
std::map<int, int> ChartRepository::Session::GoalRecommendationCounts(int tableId, const std::string &chartSha256, int lnMode) {
  ScoreRepository::PreparedScoreQueryDatabase prepared(impl_->scoreRepository(), *this);
  if (prepared.error()) throw std::runtime_error(*prepared.error());
  auto *db = impl_->database();
  const bool hasGoals = recommendationGoalsExist(db);
  SqliteStatementHandle query;
  if (prepareSqliteStatement(db, chart_goals::recommendationCandidatesSql(hasGoals, lnMode, chartSha256.empty() ? 0 : 1) +
      " SELECT target, COUNT(DISTINCT sha256) FROM candidates AS candidate WHERE 1=1" + chart_goals::tableFilter("candidate.sha256", tableId) + " GROUP BY target", query) != SQLITE_OK ||
      (!chartSha256.empty() && sqlite3_bind_text(query, 1, chartSha256.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK))
    throw std::runtime_error(sqliteDatabaseError(db));
  std::map<int, int> counts;
  int rc;
  while ((rc = sqlite3_step(query)) == SQLITE_ROW)
    counts[sqlite3_column_int(query, 0)] = sqlite3_column_int(query, 1);
  if (rc != SQLITE_DONE) throw std::runtime_error(sqliteDatabaseError(db));
  query.reset();
  if (prepareSqliteStatement(db, chart_goals::gaugeRecommendationCandidatesSql(hasGoals, lnMode) +
      " SELECT target,COUNT(DISTINCT chart_sha256) FROM candidates AS candidate WHERE 1=1" + std::string(chartSha256.empty() ? "" : " AND candidate.chart_sha256=?1") + chart_goals::tableFilter("candidate.chart_sha256", tableId) + " GROUP BY target", query) != SQLITE_OK ||
      (!chartSha256.empty() && sqlite3_bind_text(query, 1, chartSha256.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK))
    throw std::runtime_error(sqliteDatabaseError(db));
  while ((rc = sqlite3_step(query)) == SQLITE_ROW)
    counts[sqlite3_column_int(query, 0)] = sqlite3_column_int(query, 1);
  if (rc != SQLITE_DONE) throw std::runtime_error(sqliteDatabaseError(db));
  return counts;
}
std::unordered_set<std::string> ChartRepository::Session::GoalRecommendationHashes() {
  ScoreRepository::PreparedScoreQueryDatabase prepared(impl_->scoreRepository(), *this);
  if (prepared.error()) throw std::runtime_error(*prepared.error());
  auto *db = impl_->database();
  SqliteStatementHandle query;
  if (prepareSqliteStatement(db, chart_goals::recommendationChartHashesSql(), query) != SQLITE_OK)
    throw std::runtime_error(sqliteDatabaseError(db));
  std::unordered_set<std::string> hashes;
  int rc;
  while ((rc = sqlite3_step(query)) == SQLITE_ROW)
    hashes.insert(sqliteColumnString(query, 0));
  if (rc != SQLITE_DONE) throw std::runtime_error(sqliteDatabaseError(db));
  return hashes;
}
std::vector<GoalRecommendation> ChartRepository::Session::GoalRecommendations(int target, int offset, int tableId, bool sortTable, const std::string &chartSha256, int lnMode) {
  target = normalizeClearLamp(target);
  ScoreRepository::PreparedScoreQueryDatabase prepared(impl_->scoreRepository(), *this);
  if (prepared.error()) throw std::runtime_error(*prepared.error());
  auto *db = impl_->database();
  const bool hasGoals = recommendationGoalsExist(db);
  SqliteStatementHandle query;
  if (prepareSqliteStatement(db, (target>=kClearTypeLightAssistedEasyClearRank ? chart_goals::gaugeRecommendationPageSql(tableId, sortTable, hasGoals, !chartSha256.empty(), lnMode) : chart_goals::recommendationPageSql(tableId, sortTable, hasGoals, !chartSha256.empty(), lnMode)), query) != SQLITE_OK ||
      sqlite3_bind_int(query, 1, target) != SQLITE_OK || sqlite3_bind_int(query, 2, std::max(0, offset)) != SQLITE_OK ||
      (!chartSha256.empty() && sqlite3_bind_text(query, 3, chartSha256.c_str(), -1, SQLITE_TRANSIENT) != SQLITE_OK))
    throw std::runtime_error(sqliteDatabaseError(db));
  std::vector<GoalRecommendation> rows;
  int rc;
  while ((rc = sqlite3_step(query)) == SQLITE_ROW) {
    if (target>=kClearTypeLightAssistedEasyClearRank) {
      rows.push_back({.sha256=sqliteColumnString(query, 0), .longNoteMode=sqlite3_column_int(query, 1),
          .target=sqlite3_column_int(query, 2), .remaining=sqlite3_column_int(query, 8),
          .gaugeValue=static_cast<float>(sqlite3_column_double(query, 3)),
          .gaugeBorder=static_cast<float>(sqlite3_column_double(query, 4)), .deathNotes=sqlite3_column_int(query, 5),
          .totalNotes=sqlite3_column_int(query, 6)});
    } else rows.push_back({sqliteColumnString(query, 0), sqlite3_column_int(query, 1), sqlite3_column_int(query, 2),
                          sqlite3_column_int(query, 3), sqlite3_column_int(query, 4), sqlite3_column_int(query, 5)});
  }
  if (rc != SQLITE_DONE) throw std::runtime_error(sqliteDatabaseError(db));
  return rows;
}
