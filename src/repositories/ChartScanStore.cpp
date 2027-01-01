#include "../archive/ArchiveSourceAccess.h"
#include "ChartRepository.h"
#include "ChartRepositoryInternal.h"

#include "../ArchiveFile.h"
#include "../BmsMetadataText.h"
#include "../path.h"
#include "ChartStorageIdentity.h"
#include "ScoreMigrationStatus.h"
#include "SqliteRAII.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

namespace {
using asobmshow::bms_metadata::normalizedHash;

void logSqlErrorText(const char *context, const std::string &error) {
  std::cerr << "SQL error while " << context << ": " << error << "\n";
}

void logSqlError(const char *context, sqlite3 *database) {
  logSqlErrorText(context, sqliteDatabaseError(database));
}

void logSdlSqlErrorText(const char *context, const std::string &error) {
  SDL_Log("SQL error while %s: %s", context, error.c_str());
}

void logSdlSqlError(const char *context, sqlite3 *database) {
  logSdlSqlErrorText(context, sqliteDatabaseError(database));
}

sqlite3_int64 clampSqlInteger(std::uint64_t value) {
  return value > static_cast<std::uint64_t>(
                     std::numeric_limits<sqlite3_int64>::max())
             ? std::numeric_limits<sqlite3_int64>::max()
             : static_cast<sqlite3_int64>(value);
}

// Lexicographic successor of a binary string: increment the last byte that is
// not 0xFF and truncate any trailing 0xFF bytes. This yields the upper bound
// of the prefix interval [input, bound): every string that has `input` as a
// prefix compares strictly less than the bound under memcmp ordering. (It is
// not the literal immediate successor, which would be input + '\0'.) Returns
// an empty string when every byte is 0xFF, meaning no finite bound exists.
std::string sqliteLexicographicSuccessor(const std::string &text) {
  std::string upper = text;
  for (std::size_t i = upper.size(); i > 0; --i) {
    unsigned char &byte = reinterpret_cast<unsigned char &>(upper[i - 1]);
    if (byte != 0xFF) {
      ++byte;
      upper.resize(i);
      return upper;
    }
  }
  return std::string();
}

sqlite3_int64 fileTimeToSqlNs(std::filesystem::file_time_type time) {
  const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(
                         time.time_since_epoch())
                         .count();
  if (nanos > std::numeric_limits<sqlite3_int64>::max()) {
    return std::numeric_limits<sqlite3_int64>::max();
  }
  if (nanos < std::numeric_limits<sqlite3_int64>::min()) {
    return std::numeric_limits<sqlite3_int64>::min();
  }
  return static_cast<sqlite3_int64>(nanos);
}

bool archiveFileStateForDatabase(const std::filesystem::path &path,
                                 sqlite3_int64 &archiveSize,
                                 sqlite3_int64 &mtimeNs) {
  std::uintmax_t size = 0;
  std::filesystem::file_time_type mtime{};
  if (!archive_source::fileState(path, size, mtime)) return false;
  archiveSize =
      clampSqlInteger(static_cast<std::uint64_t>(std::min<std::uintmax_t>(
          size, std::numeric_limits<std::uint64_t>::max())));
  mtimeNs = fileTimeToSqlNs(mtime);
  return true;
}

std::filesystem::path storedPathFromDatabase(const std::string &text) {
  std::filesystem::path path(utf8_to_path_t(text));
  if (!path.empty()) {
    chart_storage_identity::ToAbsolutePath(path);
  }
  return path;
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
  return first != relative.end() && *first != std::filesystem::path("..") &&
         *first != std::filesystem::path(".");
}

const char *insertChartMetaSql() {
  return "INSERT INTO chart_meta ("
         "path,"
         "md5,"
         "sha256,"
         "title,"
         "subtitle,"
         "genre,"
         "artist,"
         "sub_artist,"
         "folder,"
         "stage_file,"
         "banner,"
         "back_bmp,"
         "preview,"
         "level,"
         "difficulty,"
         "total,"
         "has_total,"
         "bpm,"
         "max_bpm,"
         "min_bpm,"
         "length,"
         "rank,"
         "player,"
         "keys,"
         "total_notes,"
         "total_long_notes,"
         "total_scratch_notes,"
         "total_backspin_notes,"
         "ln_mode,"
         "has_document,"
         "has_bpm_stop,"
         "has_scroll_change,"
         "add_date,"
         "total_landmine_notes,"
         "has_random_sequence,"
         "most_prevalent_bpm,"
         "has_bga,"
         "source_priority,"
         "source_archive_size,"
         "rank_type,total_is_relative,bmson_mode_hint,"
         "parser_generation,source_file_size,source_mtime_ns,explicit_preview,source_change_ns"
         ") VALUES("
         "@path,"
         "@md5,"
         "@sha256,"
         "@title,"
         "@subtitle,"
         "@genre,"
         "@artist,"
         "@sub_artist,"
         "@folder,"
         "@stage_file,"
         "@banner,"
         "@back_bmp,"
         "@preview,"
         "@level,"
         "@difficulty,"
         "@total,"
         "@has_total,"
         "@bpm,"
         "@max_bpm,"
         "@min_bpm,"
         "@length,"
         "@rank,"
         "@player,"
         "@keys,"
         "@total_notes,"
         "@total_long_notes,"
         "@total_scratch_notes,"
         "@total_backspin_notes,"
         "@ln_mode,"
         "@has_document,"
         "@has_bpm_stop,"
         "@has_scroll_change,"
         "@add_date,"
         "@total_landmine_notes,"
         "@has_random_sequence,"
         "@most_prevalent_bpm,"
         "@has_bga,"
         "@source_priority,"
         "@source_archive_size,"
         "@rank_type,@total_is_relative,@bmson_mode_hint,"
         "@parser_generation,@source_file_size,@source_mtime_ns,@explicit_preview,@source_change_ns"
         ") ON CONFLICT(path) DO UPDATE SET "
         "md5=excluded.md5,"
         "sha256=excluded.sha256,"
         "title=excluded.title,"
         "subtitle=excluded.subtitle,"
         "genre=excluded.genre,"
         "artist=excluded.artist,"
         "sub_artist=excluded.sub_artist,"
         "folder=excluded.folder,"
         "stage_file=excluded.stage_file,"
         "banner=excluded.banner,"
         "back_bmp=excluded.back_bmp,"
         "preview=excluded.preview,"
         "level=excluded.level,"
         "difficulty=excluded.difficulty,"
         "total=excluded.total,"
         "has_total=excluded.has_total,"
         "bpm=excluded.bpm,"
         "max_bpm=excluded.max_bpm,"
         "min_bpm=excluded.min_bpm,"
         "length=excluded.length,"
         "rank=excluded.rank,"
         "rank_type=excluded.rank_type,"
         "total_is_relative=excluded.total_is_relative,"
         "bmson_mode_hint=excluded.bmson_mode_hint,"
         "player=excluded.player,"
         "keys=excluded.keys,"
         "total_notes=excluded.total_notes,"
         "total_long_notes=excluded.total_long_notes,"
         "total_scratch_notes=excluded.total_scratch_notes,"
         "total_backspin_notes=excluded.total_backspin_notes,"
         "ln_mode=excluded.ln_mode,"
         "has_document=excluded.has_document,"
         "has_bpm_stop=excluded.has_bpm_stop,"
         "has_scroll_change=excluded.has_scroll_change,"
         "total_landmine_notes=excluded.total_landmine_notes,"
         "has_random_sequence=excluded.has_random_sequence,"
         "most_prevalent_bpm=excluded.most_prevalent_bpm,"
         "has_bga=excluded.has_bga,"
         "source_priority=excluded.source_priority,"
         "source_archive_size=excluded.source_archive_size,"
         "parser_generation=excluded.parser_generation,"
         "source_file_size=excluded.source_file_size,"
         "source_mtime_ns=excluded.source_mtime_ns,"
         "source_change_ns=excluded.source_change_ns,"
         "explicit_preview=excluded.explicit_preview";
}

bool bindAndInsertChartMeta(
    sqlite3 *database, sqlite3_stmt *statement,
    const bms_parser::ChartMeta &chartMeta,
    const std::optional<ChartSourcePreference> &sourcePreferenceHint,
    bool hasDocument, ChartSequenceFeatures sequenceFeatures,
    std::int64_t addDateSeconds, ChartScanFileState file = {}) {
  if (statement == nullptr) {
    logSdlSqlErrorText("inserting a chart", "statement is not prepared");
    return false;
  }
  ChartSourcePreference sourcePreference;
  if (sourcePreferenceHint.has_value()) {
    sourcePreference = *sourcePreferenceHint;
  } else {
    const auto inferred =
        archive_file::sourcePreferenceForPath(chartMeta.BmsPath);
    sourcePreference = {
        .priority = inferred.priority,
        .archiveSize = inferred.archiveSize,
    };
  }

  bindSqliteText(statement, 1,
                 chart_storage_identity::StoredPathText(chartMeta.BmsPath));
  bindSqliteText(statement, 2, normalizedHash(chartMeta.MD5));
  bindSqliteText(statement, 3, normalizedHash(chartMeta.SHA256));
  bindSqliteText(statement, 4, chartMeta.Title);
  bindSqliteText(statement, 5, chartMeta.SubTitle);
  bindSqliteText(statement, 6, chartMeta.Genre);
  bindSqliteText(statement, 7, chartMeta.Artist);
  bindSqliteText(statement, 8, chartMeta.SubArtist);

  bindSqliteText(
      statement, 9,
      chart_storage_identity::StoredFolderPathText(chartMeta.Folder));
  bindSqliteText(statement, 10, fspath_to_utf8(chartMeta.StageFile));
  bindSqliteText(statement, 11, fspath_to_utf8(chartMeta.Banner));
  bindSqliteText(statement, 12, fspath_to_utf8(chartMeta.BackBmp));
  bindSqliteText(statement, 13, fspath_to_utf8(chartMeta.Preview));
  sqlite3_bind_double(statement, 14, chartMeta.PlayLevel);
  sqlite3_bind_int(statement, 15, chartMeta.Difficulty);
  sqlite3_bind_double(statement, 16, chartMeta.Total);
  sqlite3_bind_int(statement, 17, chartMeta.HasTotal ? 1 : 0);
  sqlite3_bind_double(statement, 18, chartMeta.Bpm);
  sqlite3_bind_double(statement, 19, chartMeta.MaxBpm);
  sqlite3_bind_double(statement, 20, chartMeta.MinBpm);
  sqlite3_bind_int64(statement, 21, chartMeta.PlayLength);
  sqlite3_bind_int(statement, 22, chartMeta.Rank);
  sqlite3_bind_int(statement, 23, chartMeta.Player);
  sqlite3_bind_int(statement, 24, chartMeta.KeyMode);
  sqlite3_bind_int(statement, 25, chartMeta.TotalNotes);
  sqlite3_bind_int(statement, 26, chartMeta.TotalLongNotes);
  sqlite3_bind_int(statement, 27, chartMeta.TotalScratchNotes);
  sqlite3_bind_int(statement, 28, chartMeta.TotalBackSpinNotes);
  sqlite3_bind_int(statement, 29, chartMeta.LnMode);
  sqlite3_bind_int(statement, 30, hasDocument ? 1 : 0);
  sqlite3_bind_int(statement, 31, sequenceFeatures.hasBpmStop ? 1 : 0);
  sqlite3_bind_int(statement, 32, sequenceFeatures.hasScrollChange ? 1 : 0);
  sqlite3_bind_int64(statement, 33, addDateSeconds);
  sqlite3_bind_int(statement, 34, chartMeta.TotalLandmineNotes);
  sqlite3_bind_int(statement, 35, chartMeta.RandomValues.empty() ? 0 : 1);
  sqlite3_bind_double(statement, 36, chartMeta.MostPrevalentBpm);
  sqlite3_bind_int(statement, 37, sequenceFeatures.hasBga ? 1 : 0);
  sqlite3_bind_int(statement, 38, sourcePreference.priority);
  sqlite3_bind_int64(statement, 39,
                     clampSqlInteger(sourcePreference.archiveSize));
  sqlite3_bind_int(statement, 40, static_cast<int>(chartMeta.RankType));
  sqlite3_bind_int(statement, 41, chartMeta.TotalIsRelative ? 1 : 0);
  const auto modeHint = chartMeta.Values.find("bmson.mode_hint");
  bindSqliteText(statement, 42, modeHint == chartMeta.Values.end() ? "" : modeHint->second);
  sqlite3_bind_int(statement, 43, file.parserGeneration);
  sqlite3_bind_int64(statement, 44, file.size);
  sqlite3_bind_int64(statement, 45, file.mtimeNs);
  sqlite3_bind_int(statement, 46, file.explicitPreview);
  sqlite3_bind_int64(statement, 47, file.changeNs);
  if (sqlite3_step(statement) != SQLITE_DONE) {
    logSdlSqlError("inserting a chart", database);
    return false;
  }
  return true;
}

bool selectScanCheckpoint(sqlite3 *database, ChartScanCheckpoint &checkpoint) {
  const char *query =
      "SELECT scan_signature, phase, next_index, sub_index, last_path, "
      "archive_path, archive_size, archive_mtime_ns, last_inner_path "
      "FROM chart_scan_checkpoint WHERE id = 1";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "selecting chart scan checkpoint",
                                    logSqlErrorText)) {
    return false;
  }
  if (sqlite3_step(statement.get()) != SQLITE_ROW) {
    return true;
  }
  checkpoint.found = true;
  checkpoint.scanSignature = sqliteColumnString(statement.get(), 0);
  checkpoint.phase = sqliteColumnString(statement.get(), 1);
  checkpoint.nextIndex = std::max(0, sqlite3_column_int(statement.get(), 2));
  checkpoint.subIndex = std::max(0, sqlite3_column_int(statement.get(), 3));
  checkpoint.lastPath =
      storedPathFromDatabase(sqliteColumnString(statement.get(), 4));
  checkpoint.archivePath =
      storedPathFromDatabase(sqliteColumnString(statement.get(), 5));
  checkpoint.archiveSize = sqlite3_column_int64(statement.get(), 6);
  checkpoint.archiveMtimeNs = sqlite3_column_int64(statement.get(), 7);
  checkpoint.lastInnerPath = sqliteColumnString(statement.get(), 8);
  return true;
}

bool upsertScanCheckpoint(sqlite3 *database,
                          const ChartScanCheckpoint &checkpoint) {
  const char *query =
      "INSERT INTO chart_scan_checkpoint "
      "(id, scan_signature, phase, next_index, sub_index, last_path, "
      "archive_path, archive_size, archive_mtime_ns, last_inner_path, "
      "updated_at) VALUES (1, ?, ?, ?, ?, ?, ?, ?, ?, ?, "
      "CURRENT_TIMESTAMP) "
      "ON CONFLICT(id) DO UPDATE SET "
      "scan_signature = excluded.scan_signature,"
      "phase = excluded.phase,"
      "next_index = excluded.next_index,"
      "sub_index = excluded.sub_index,"
      "last_path = excluded.last_path,"
      "archive_path = excluded.archive_path,"
      "archive_size = excluded.archive_size,"
      "archive_mtime_ns = excluded.archive_mtime_ns,"
      "last_inner_path = excluded.last_inner_path,"
      "updated_at = CURRENT_TIMESTAMP";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "preparing chart scan checkpoint upsert",
                                    logSqlErrorText)) {
    return false;
  }
  bindSqliteText(statement.get(), 1, checkpoint.scanSignature);
  bindSqliteText(statement.get(), 2, checkpoint.phase);
  sqlite3_bind_int(statement.get(), 3, std::max(0, checkpoint.nextIndex));
  sqlite3_bind_int(statement.get(), 4, std::max(0, checkpoint.subIndex));
  bindSqliteText(statement.get(), 5,
                 chart_storage_identity::StoredPathText(checkpoint.lastPath));
  bindSqliteText(
      statement.get(), 6,
      chart_storage_identity::StoredPathText(checkpoint.archivePath));
  sqlite3_bind_int64(statement.get(), 7, checkpoint.archiveSize);
  sqlite3_bind_int64(statement.get(), 8, checkpoint.archiveMtimeNs);
  bindSqliteText(statement.get(), 9, checkpoint.lastInnerPath);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("upserting chart scan checkpoint", database);
    return false;
  }
  return true;
}

bool clearScanCheckpoint(sqlite3 *database) {
  // Discarding a stale resume cursor does not confirm the partial catalog.
  if (!executeSqliteLogged(database, "DELETE FROM chart_scan_checkpoint",
                           "clearing chart scan checkpoint", logSqlErrorText)) {
    return false;
  }
  return executeSqliteLogged(
      database, "DELETE FROM chart_scan_completed_archive",
      "clearing completed archive records", logSqlErrorText);
}

bool recordCompletedArchive(sqlite3 *database,
                            const CompletedArchiveRecord &record) {
  const char *query =
      "INSERT INTO chart_scan_completed_archive "
      "(archive_path, archive_size, mtime_ns) VALUES (?, ?, ?) "
      "ON CONFLICT(archive_path, archive_size, mtime_ns) DO NOTHING";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "recording completed archive",
                                    logSqlErrorText)) {
    return false;
  }
  bindSqliteText(
      statement.get(), 1,
      chart_storage_identity::StoredPathText(record.path));
  sqlite3_bind_int64(statement.get(), 2, record.size);
  sqlite3_bind_int64(statement.get(), 3, record.mtimeNs);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("recording completed archive", database);
    return false;
  }
  return true;
}

bool selectCompletedArchives(
    sqlite3 *database, std::vector<CompletedArchiveRecord> &records) {
  const char *query =
      "SELECT archive_path, archive_size, mtime_ns "
      "FROM chart_scan_completed_archive";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "selecting completed archives",
                                    logSqlErrorText)) {
    return false;
  }
  while (sqlite3_step(statement.get()) == SQLITE_ROW) {
    records.push_back({
        .path = storedPathFromDatabase(
            sqliteColumnString(statement.get(), 0)),
        .size = sqlite3_column_int64(statement.get(), 1),
        .mtimeNs = sqlite3_column_int64(statement.get(), 2),
    });
  }
  return true;
}

bool clearMetadataRebuildRequired(sqlite3 *database) {
  bool exists = false;
  if (const auto error = querySqliteTableExists(
          database, "chart_meta_rebuild_state", exists)) {
    logSqlErrorText("checking chart metadata rebuild state table", *error);
    return false;
  }
  if (!exists) {
    return true;
  }
  std::string error;
  SqliteTransactionHandle transaction(
      database, "SAVEPOINT chart_metadata_rebuild_completion", error,
      "RELEASE chart_metadata_rebuild_completion",
      "ROLLBACK TO chart_metadata_rebuild_completion; "
      "RELEASE chart_metadata_rebuild_completion");
  if (!transaction.active()) {
    logSqlErrorText("starting chart metadata rebuild completion", error);
    return false;
  }
  const char *query =
      "INSERT INTO chart_meta_rebuild_state (id, required, updated_at) "
      "VALUES (1, ?, CURRENT_TIMESTAMP) "
      "ON CONFLICT(id) DO UPDATE SET required = excluded.required, "
      "updated_at = CURRENT_TIMESTAMP";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
                                    "preparing chart metadata rebuild state",
                                    logSqlErrorText)) {
    return false;
  }
  sqlite3_bind_int(statement.get(), 1, 0);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("updating chart metadata rebuild state", database);
    return false;
  }
  statement.reset();
  // The scanner calls this only after a complete library traversal. Retain
  // the date snapshot on any failure so a subsequent scan can still restore it.
  for (const auto *cleanup : {
           "DROP TRIGGER IF EXISTS restore_chart_meta_rebuild_add_date",
           "DROP TABLE IF EXISTS chart_meta_rebuild_add_dates"}) {
    if (const auto failure = executeSqlite(database, cleanup)) {
      logSqlErrorText("finishing chart rebuild added-date restoration", *failure);
      return false;
    }
  }
  if (!transaction.commit(error)) {
    logSqlErrorText("committing chart metadata rebuild completion", error);
    return false;
  }
  return true;
}

// A scoped refresh binds one indexed range per disjoint requested root. The
// prepared statement is reused across roots, with no whole-library result set.
template<class Row>
bool visitScopedRows(sqlite3 *database, const char *selectSql,
                     std::span<const std::filesystem::path> roots, Row row,
                     const std::function<bool()> &checkpoint = {}) {
  std::vector<std::string> keys;
  for (const auto &root : roots) {
    auto key = chart_storage_identity::StoredFolderPathText(root);
    if (!key.empty()) keys.push_back(std::move(key));
  }
  std::ranges::sort(keys);
  std::vector<std::string> minimal;
  std::set<std::string, std::less<>> retainedPrefixes;
  for (const auto &key : keys) {
    if (!minimal.empty() && key == minimal.back()) continue;
    bool covered = false;
    for (auto separator = key.find(std::filesystem::path::preferred_separator);
         separator != std::string::npos;
         separator = key.find(std::filesystem::path::preferred_separator, separator + 1)) {
      if (retainedPrefixes.contains(std::string_view(key).substr(0, separator + 1))) {
        covered = true;
        break;
      }
    }
    if (covered) continue;
    minimal.push_back(key);
    auto prefix = key;
    if (prefix.back() != std::filesystem::path::preferred_separator)
      prefix += std::filesystem::path::preferred_separator;
    retainedPrefixes.insert(std::move(prefix));
  }
  const bool scoped = !roots.empty();
  std::string query = selectSql;
  if (scoped) query += " WHERE path = ?1 OR (path >= ?2 AND path < ?3)";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(database, query, statement,
      "selecting scoped scan rows", logSqlErrorText)) throw std::runtime_error("Cannot prepare scan scope query");
  auto read = [&] {
    int status;
    while ((status = sqlite3_step(statement.get())) == SQLITE_ROW) {
      if (checkpoint && !checkpoint()) return false;
      row(statement.get());
    }
    if (status != SQLITE_DONE) throw std::runtime_error("Cannot read scan scope query");
    return true;
  };
  if (!scoped) return read();
  for (const auto &key : minimal) {
    std::string prefix = key;
    if (prefix.back() != std::filesystem::path::preferred_separator)
      prefix += std::filesystem::path::preferred_separator;
    sqlite3_reset(statement.get()); sqlite3_clear_bindings(statement.get());
    bindSqliteText(statement.get(), 1, key);
    bindSqliteText(statement.get(), 2, prefix);
    bindSqliteText(statement.get(), 3, sqliteLexicographicSuccessor(prefix));
    if (!read()) return false;
  }
  return true;
}

ChartScanSnapshot loadScanSnapshot(sqlite3 *database,
                                   ChartScanSnapshotLoad load, const std::vector<std::filesystem::path> &roots) {
  ChartScanSnapshot snapshot;
  if (load == ChartScanSnapshotLoad::Full) {
    chart_repository_detail::SelectAllChartMeta(database, snapshot.charts);
  }

  if (load == ChartScanSnapshotLoad::Full ||
      load == ChartScanSnapshotLoad::Reconcile) {
    visitScopedRows(database, "SELECT path FROM solid_archives", roots, [&](sqlite3_stmt *row) {
      snapshot.solidArchives.push_back({.path = storedPathFromDatabase(sqliteColumnString(row, 0))});
    });
    visitScopedRows(database,
        "SELECT path, archive_size, mtime_ns, solid, uncompressed_size, file_count, chart_count, recognition_version FROM archive_scan_cache",
        roots, [&](sqlite3_stmt *row) {
      snapshot.archiveCache.push_back({
          .path = storedPathFromDatabase(sqliteColumnString(row, 0)),
          .archiveSize = sqlite3_column_int64(row, 1), .mtimeNs = sqlite3_column_int64(row, 2),
          .solid = sqlite3_column_int(row, 3) != 0,
          .uncompressedSize = static_cast<std::uint64_t>(std::max<sqlite3_int64>(0, sqlite3_column_int64(row, 4))),
          .fileCount = std::max(0, sqlite3_column_int(row, 5)), .chartCount = sqlite3_column_int(row, 6),
          .recognitionVersion = sqlite3_column_int(row, 7)});
    });
  }
  // Completion markers and checkpoint belong to the shared resumable scan;
  // scoped refreshes must preserve markers for the rest of that scan.

  selectCompletedArchives(database, snapshot.completedArchives);
  ChartScanCheckpoint checkpoint;
  if (selectScanCheckpoint(database, checkpoint) && checkpoint.found) {
    snapshot.checkpoint = std::move(checkpoint);
  }
  return snapshot;
}
} // namespace

bool ChartRepository::Session::InsertChartMeta(
    bms_parser::ChartMeta &chartMeta) {
  sqlite3 *database = impl_->database();
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          database, insertChartMetaSql(), statement,
          "preparing statement to insert a chart", logSdlSqlErrorText)) {
    return false;
  }
  if (!bindAndInsertChartMeta(database, statement.get(), chartMeta,
                              std::nullopt, false, {},
                              std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now()
                                      .time_since_epoch())
                                  .count())) {
    return false;
  }
  chart_repository_detail::BumpLibraryRevision({chartMeta.Folder.empty() ? chartMeta.BmsPath.parent_path() : chartMeta.Folder});
  return true;
}

struct ChartRepository::Session::ScanBatch::Impl {
  explicit Impl(std::shared_ptr<ChartSessionStorage> storageValue)
      : storage(std::move(storageValue)),
        addDateSeconds(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch())
                .count()) {
    if (!beginTransaction()) {
      return;
    }
    ready = true;
  }

  sqlite3 *database() const { return storage->database(); }

  bool beginTransaction() {
    std::string error;
    auto next =
        std::make_unique<SqliteTransactionHandle>(database(), "BEGIN", error);
    if (!next->active()) {
      SDL_Log("Failed to begin chart scan transaction: %s", error.c_str());
      return false;
    }
    transaction = std::move(next);
    return true;
  }

  bool commitTransaction() {
    if (transaction == nullptr || !transaction->active()) {
      return false;
    }
    std::string error;
    if (!transaction->commit(error)) {
      SDL_Log("Failed to commit chart scan transaction: %s", error.c_str());
      return false;
    }
    transaction.reset();
    if (unknownRoots || !changedRoots.empty()) {
      // A maintenance refresh can discover external edits after the optimizer's
      // last evidence check. Its report cannot account for every scan change.
      chart_repository_detail::BumpLibraryRevision(unknownRoots ? std::vector<std::filesystem::path>{} :
          std::vector<std::filesystem::path>(changedRoots.begin(), changedRoots.end()));
      changedRoots.clear(); unknownRoots = false;
    }
    return true;
  }

  void noteRoot(const std::filesystem::path &root) {
    if (unknownRoots) return;
    changedRoots.insert(root.lexically_normal());
    if (root.empty() || changedRoots.size() > 4096) { changedRoots.clear(); unknownRoots = true; }
  }

  void noteChanged(const std::filesystem::path &root) {
    if (sqlite3_changes(database()) > 0) {
      ++changedCount;
      noteRoot(root);
    }
  }

  void noteFolderChanged(const std::filesystem::path &root, bool changed = true) {
    if (changed) noteRoot(root);
  }

  bool ensureChartInsertStatement() {
    if (chartInsertStatementReady) {
      return true;
    }
    if (chartInsertStatementAttempted) {
      return false;
    }
    chartInsertStatementAttempted = true;
    chartInsertStatementReady = prepareSqliteStatementLogged(
        database(), insertChartMetaSql(), chartInsertStatement,
        "preparing statement to insert chart scan batch", logSdlSqlErrorText);
    return chartInsertStatementReady;
  }

  bool ensureChartFolderMetadataUpdateStatement() {
    if (chartFolderMetadataUpdateStatementReady) {
      return true;
    }
    if (chartFolderMetadataUpdateStatementAttempted) {
      return false;
    }
    chartFolderMetadataUpdateStatementAttempted = true;
    chartFolderMetadataUpdateStatementReady = prepareSqliteStatementLogged(
        database(),
        "UPDATE chart_meta SET has_document = ?1, preview = ?3, "
        "source_mtime_ns = ?4, source_change_ns = ?5 WHERE path = ?2 "
        "AND (has_document IS NOT ?1 OR preview IS NOT ?3 OR source_change_ns IS NOT ?5)",
        chartFolderMetadataUpdateStatement,
        "preparing chart folder metadata update", logSdlSqlErrorText);
    return chartFolderMetadataUpdateStatementReady;
  }

  bool ensureSourcePreferenceUpdateStatement() {
    if (sourcePreferenceUpdateStatementReady) {
      return true;
    }
    if (sourcePreferenceUpdateStatementAttempted) {
      return false;
    }
    sourcePreferenceUpdateStatementAttempted = true;
    sourcePreferenceUpdateStatementReady = prepareSqliteStatementLogged(
        database(),
        "UPDATE chart_meta SET source_priority = ?, source_archive_size = ? "
        "WHERE path = ? AND (source_priority IS NULL OR source_priority != ? "
        "OR source_archive_size IS NULL OR source_archive_size != ?)",
        sourcePreferenceUpdateStatement,
        "preparing chart source preference update", logSdlSqlErrorText);
    return sourcePreferenceUpdateStatementReady;
  }

  std::shared_ptr<ChartSessionStorage> storage;
  std::unique_ptr<SqliteTransactionHandle> transaction;
  SqliteStatementHandle chartInsertStatement;
  SqliteStatementHandle chartFolderMetadataUpdateStatement;
  SqliteStatementHandle sourcePreferenceUpdateStatement;
  const std::int64_t addDateSeconds;
  int changedCount = 0;
  std::set<std::filesystem::path> changedRoots;
  bool unknownRoots = false;
  bool ready = false;
  bool committed = false;
  bool chartInsertStatementAttempted = false;
  bool chartInsertStatementReady = false;
  bool chartFolderMetadataUpdateStatementAttempted = false;
  bool chartFolderMetadataUpdateStatementReady = false;
  bool sourcePreferenceUpdateStatementAttempted = false;
  bool sourcePreferenceUpdateStatementReady = false;
};

ChartRepository::Session::ScanBatch::ScanBatch(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

ChartRepository::Session::ScanBatch::~ScanBatch() = default;
ChartRepository::Session::ScanBatch::ScanBatch(ScanBatch &&) noexcept = default;
ChartRepository::Session::ScanBatch &
ChartRepository::Session::ScanBatch::operator=(ScanBatch &&) noexcept = default;

bool ChartRepository::Session::ScanBatch::UpsertChart(
    const bms_parser::ChartMeta &meta,
    std::optional<ChartSourcePreference> sourcePreference, bool hasDocument,
    ChartSequenceFeatures sequenceFeatures, ChartScanFileState file) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  if (!impl_->ensureChartInsertStatement()) {
    return false;
  }
  sqlite3_reset(impl_->chartInsertStatement.get());
  sqlite3_clear_bindings(impl_->chartInsertStatement.get());
  if (!bindAndInsertChartMeta(impl_->database(),
                              impl_->chartInsertStatement.get(), meta,
                              sourcePreference, hasDocument,
                              sequenceFeatures, impl_->addDateSeconds, file)) {
    return false;
  }
  impl_->noteChanged(meta.Folder.empty() ? meta.BmsPath.parent_path() : meta.Folder);
  return true;
}

bool ChartRepository::Session::ScanBatch::UpdateChartFolderMetadata(
    const std::filesystem::path &path, bool hasDocument, std::string_view preview,
    const ChartScanFileState &file) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  if (!impl_->ensureChartFolderMetadataUpdateStatement()) {
    return false;
  }
  sqlite3_reset(impl_->chartFolderMetadataUpdateStatement.get());
  sqlite3_clear_bindings(impl_->chartFolderMetadataUpdateStatement.get());
  sqlite3_bind_int(impl_->chartFolderMetadataUpdateStatement.get(), 1,
                   hasDocument ? 1 : 0);
  sqlite3_bind_int64(impl_->chartFolderMetadataUpdateStatement.get(), 4, file.mtimeNs);
  sqlite3_bind_int64(impl_->chartFolderMetadataUpdateStatement.get(), 5, file.changeNs);
  if (!bindSqliteText(impl_->chartFolderMetadataUpdateStatement.get(), 2,
                      chart_storage_identity::StoredPathText(path)) ||
      !bindSqliteText(impl_->chartFolderMetadataUpdateStatement.get(), 3,
                      std::string(preview))) return false;
  if (sqlite3_step(impl_->chartFolderMetadataUpdateStatement.get()) !=
      SQLITE_DONE) {
    logSqlError("updating chart folder metadata", impl_->database());
    return false;
  }
  if (sqlite3_changes(impl_->database()) > 0) {
    impl_->noteChanged(path.parent_path());
  }
  return true;
}

bool ChartRepository::Session::ScanBatch::DeleteChart(
    const std::filesystem::path &path) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  std::filesystem::path relative = path;
  chart_storage_identity::ToRelativePath(relative);
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "DELETE FROM chart_meta WHERE path = @path",
          statement, "preparing statement to delete a chart",
          logSqlErrorText)) {
    return false;
  }
  bindSqliteText(statement.get(), 1, fspath_to_utf8(relative));
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("deleting a chart", impl_->database());
    return false;
  }
  impl_->noteChanged(path.parent_path());
  return true;
}

bool ChartRepository::Session::ScanBatch::DeleteCharts(
    std::span<const std::filesystem::path> paths) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  if (paths.empty()) {
    return true;
  }
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "DELETE FROM chart_meta WHERE path = @path",
          statement, "preparing statement to delete chart paths",
          logSqlErrorText)) {
    return false;
  }
  for (const auto &path : paths) {
    std::filesystem::path relative = path;
    chart_storage_identity::ToRelativePath(relative);
    sqlite3_reset(statement.get());
    sqlite3_clear_bindings(statement.get());
    bindSqliteText(statement.get(), 1, fspath_to_utf8(relative));
    if (sqlite3_step(statement.get()) != SQLITE_DONE) {
      logSqlError("deleting chart paths", impl_->database());
      return false;
    }
    impl_->noteChanged(path.parent_path());
  }
  return true;
}

bool ChartRepository::Session::ScanBatch::DeleteChartsInArchive(
    const std::filesystem::path &archivePath) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  // Archive chart rows are stored under the virtual path
  // archivePath/innerPath, normalized by StoredPathText the same way as the
  // archive path itself. Delete them with a single bounded range scan on the
  // path PRIMARY KEY (path >= prefix AND path < upper) instead of a LIKE scan
  // that SQLite cannot index-seek.
  std::string prefix = chart_storage_identity::StoredPathText(archivePath);
  prefix += std::filesystem::path::preferred_separator;
  const std::string upper = sqliteLexicographicSuccessor(prefix);

  std::string sql = "DELETE FROM chart_meta WHERE path >= ? ";
  if (!upper.empty()) {
    sql += "AND path < ? ";
  }

  SqliteStatementHandle deleteStatement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), sql, deleteStatement,
          "preparing archive chart delete", logSqlErrorText)) {
    return false;
  }
  int bindIndex = 1;
  bindSqliteText(deleteStatement.get(), bindIndex++, prefix);
  if (!upper.empty()) {
    bindSqliteText(deleteStatement.get(), bindIndex++, upper);
  }
  if (sqlite3_step(deleteStatement.get()) != SQLITE_DONE) {
    logSqlError("deleting archive chart", impl_->database());
    return false;
  }
  if (sqlite3_changes(impl_->database()) > 0) {
    impl_->noteChanged(archivePath);
  }
  return true;
}

bool ChartRepository::Session::ScanBatch::DeleteSolidArchive(
    const std::filesystem::path &path) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "DELETE FROM solid_archives WHERE path = ?",
          statement, "preparing solid archive delete", logSqlErrorText)) {
    return false;
  }
  bindSqliteText(statement.get(), 1,
                 chart_storage_identity::StoredPathText(path));
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("deleting solid archive", impl_->database());
    return false;
  }
  impl_->noteChanged(path);
  return true;
}

bool ChartRepository::Session::ScanBatch::DeleteArchiveCache(
    const std::filesystem::path &path) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "DELETE FROM archive_scan_cache WHERE path = ?",
          statement, "preparing archive scan cache delete", logSqlErrorText)) {
    return false;
  }
  bindSqliteText(statement.get(), 1,
                 chart_storage_identity::StoredPathText(path));
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("deleting archive scan cache", impl_->database());
    return false;
  }
  impl_->noteChanged(path);
  return true;
}

bool ChartRepository::Session::ScanBatch::UpsertSolidArchive(
    const SolidArchiveUpdate &update) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  sqlite3_int64 archiveSize = 0;
  sqlite3_int64 mtimeNs = 0;
  if (!archiveFileStateForDatabase(update.path, archiveSize, mtimeNs)) {
    return false;
  }
  const std::string name = fspath_to_utf8(update.path.filename().empty()
                                            ? update.path
                                            : update.path.filename());
  const char *query =
      "INSERT INTO solid_archives "
      "(path, name, archive_size, uncompressed_size, file_count, mtime_ns, "
      "updated_at) VALUES (?, ?, ?, ?, ?, ?, CURRENT_TIMESTAMP) "
      "ON CONFLICT(path) DO UPDATE SET "
      "name = excluded.name,"
      "archive_size = excluded.archive_size,"
      "uncompressed_size = excluded.uncompressed_size,"
      "file_count = excluded.file_count,"
      "mtime_ns = excluded.mtime_ns,"
      "updated_at = CURRENT_TIMESTAMP "
      "WHERE solid_archives.name != excluded.name "
      "OR solid_archives.archive_size != excluded.archive_size "
      "OR solid_archives.uncompressed_size != excluded.uncompressed_size "
      "OR solid_archives.file_count != excluded.file_count "
      "OR solid_archives.mtime_ns != excluded.mtime_ns";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(impl_->database(), query, statement,
                                    "preparing solid archive insert",
                                    logSqlErrorText)) {
    return false;
  }
  bindSqliteText(statement.get(), 1,
                 chart_storage_identity::StoredPathText(update.path));
  bindSqliteText(statement.get(), 2, name);
  sqlite3_bind_int64(statement.get(), 3, archiveSize);
  sqlite3_bind_int64(statement.get(), 4,
                     clampSqlInteger(update.uncompressedSize));
  sqlite3_bind_int(statement.get(), 5, std::max(0, update.fileCount));
  sqlite3_bind_int64(statement.get(), 6, mtimeNs);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("inserting solid archive", impl_->database());
    return false;
  }
  impl_->noteChanged(update.path);
  return true;
}

bool ChartRepository::Session::ScanBatch::UpsertArchiveCache(
    const ArchiveScanCacheUpdate &update) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  sqlite3_int64 archiveSize = 0;
  sqlite3_int64 mtimeNs = 0;
  if (!archiveFileStateForDatabase(update.path, archiveSize, mtimeNs)) {
    return false;
  }
  const char *query =
      "INSERT INTO archive_scan_cache "
      "(path, archive_size, mtime_ns, solid, uncompressed_size, file_count, "
      "chart_count, recognition_version, updated_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?, "
      "CURRENT_TIMESTAMP) "
      "ON CONFLICT(path) DO UPDATE SET "
      "archive_size = excluded.archive_size,"
      "mtime_ns = excluded.mtime_ns,"
      "solid = excluded.solid,"
      "uncompressed_size = excluded.uncompressed_size,"
      "file_count = excluded.file_count,"
      "chart_count = excluded.chart_count,"
      "recognition_version = excluded.recognition_version,"
      "updated_at = CURRENT_TIMESTAMP "
      "WHERE archive_scan_cache.archive_size != excluded.archive_size "
      "OR archive_scan_cache.mtime_ns != excluded.mtime_ns "
      "OR archive_scan_cache.solid != excluded.solid "
      "OR archive_scan_cache.uncompressed_size != excluded.uncompressed_size "
      "OR archive_scan_cache.file_count != excluded.file_count "
      "OR archive_scan_cache.chart_count != excluded.chart_count "
      "OR archive_scan_cache.recognition_version != excluded.recognition_version";
  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(impl_->database(), query, statement,
                                    "preparing archive scan cache upsert",
                                    logSqlErrorText)) {
    return false;
  }
  bindSqliteText(statement.get(), 1,
                 chart_storage_identity::StoredPathText(update.path));
  sqlite3_bind_int64(statement.get(), 2, archiveSize);
  sqlite3_bind_int64(statement.get(), 3, mtimeNs);
  sqlite3_bind_int(statement.get(), 4, update.solid ? 1 : 0);
  sqlite3_bind_int64(statement.get(), 5,
                     clampSqlInteger(update.uncompressedSize));
  sqlite3_bind_int(statement.get(), 6, std::max(0, update.fileCount));
  sqlite3_bind_int(statement.get(), 7, std::max(0, update.chartCount));
  sqlite3_bind_int(statement.get(), 8, update.recognitionVersion);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("upserting archive scan cache", impl_->database());
    return false;
  }
  impl_->noteChanged(update.path);
  return true;
}

bool ChartRepository::Session::ScanBatch::UpdateSourcePreference(
    const ChartSourcePreferenceUpdate &update) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  if (!impl_->ensureSourcePreferenceUpdateStatement()) {
    return false;
  }
  const sqlite3_int64 archiveSize = clampSqlInteger(update.archiveSize);
  sqlite3_reset(impl_->sourcePreferenceUpdateStatement.get());
  sqlite3_clear_bindings(impl_->sourcePreferenceUpdateStatement.get());
  sqlite3_bind_int(impl_->sourcePreferenceUpdateStatement.get(), 1,
                   update.priority);
  sqlite3_bind_int64(impl_->sourcePreferenceUpdateStatement.get(), 2,
                     archiveSize);
  bindSqliteText(impl_->sourcePreferenceUpdateStatement.get(), 3,
                 chart_storage_identity::StoredPathText(update.path));
  sqlite3_bind_int(impl_->sourcePreferenceUpdateStatement.get(), 4,
                   update.priority);
  sqlite3_bind_int64(impl_->sourcePreferenceUpdateStatement.get(), 5,
                     archiveSize);
  if (sqlite3_step(impl_->sourcePreferenceUpdateStatement.get()) !=
      SQLITE_DONE) {
    logSqlError("updating chart source preference", impl_->database());
    return false;
  }
  impl_->noteChanged(update.path.parent_path());
  return true;
}

bool ChartRepository::Session::ScanBatch::UpdateSourcePreferenceInArchive(
    const std::filesystem::path &archivePath, int priority,
    std::uint64_t archiveSize) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  // Charts inside an archive are stored under archivePath/innerPath,
  // normalized by StoredPathText the same way as the archive path itself, so
  // one bounded range scan on the path PRIMARY KEY updates the whole archive's
  // preference without a LIKE scan that SQLite cannot index-seek.
  std::string prefix = chart_storage_identity::StoredPathText(archivePath);
  prefix += std::filesystem::path::preferred_separator;
  const std::string upper = sqliteLexicographicSuccessor(prefix);

  std::string sql =
      "UPDATE chart_meta SET source_priority = ?, source_archive_size = ? "
      "WHERE path >= ? ";
  if (!upper.empty()) {
    sql += "AND path < ? ";
  }
  sql += "AND (source_priority IS NULL OR source_priority != ? OR "
         "source_archive_size IS NULL OR source_archive_size != ?)";

  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(impl_->database(), sql, statement,
                                    "preparing archive source preference update",
                                    logSqlErrorText)) {
    return false;
  }
  const sqlite3_int64 clampedArchiveSize = clampSqlInteger(archiveSize);
  int bindIndex = 1;
  sqlite3_bind_int(statement.get(), bindIndex++, priority);
  sqlite3_bind_int64(statement.get(), bindIndex++, clampedArchiveSize);
  bindSqliteText(statement.get(), bindIndex++, prefix);
  if (!upper.empty()) {
    bindSqliteText(statement.get(), bindIndex++, upper);
  }
  sqlite3_bind_int(statement.get(), bindIndex++, priority);
  sqlite3_bind_int64(statement.get(), bindIndex++, clampedArchiveSize);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("updating archive chart source preference", impl_->database());
    return false;
  }
  if (sqlite3_changes(impl_->database()) > 0) {
    impl_->noteChanged(archivePath);
  }
  return true;
}

bool ChartRepository::Session::ScanBatch::SynchronizeFolders(
    std::span<const ChartFolderScanNode> nodes,
    std::span<const std::filesystem::path> roots,
    const std::function<bool()> &checkpoint, ChartFolderSyncStats *stats) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  if (stats != nullptr) *stats = {};
  const auto canContinue = [&] { return !checkpoint || checkpoint(); };
  if (!canContinue()) {
    return false;
  }

  struct StoredFolder {
    std::string storedPath;
    std::int64_t dateSeconds = 0;
    std::int64_t addDateSeconds = 0;
  };
  std::map<std::filesystem::path, StoredFolder> stored;
  std::map<std::filesystem::path, std::vector<std::filesystem::path>>
      storedChildren;
  const auto rememberFolder = [&](sqlite3_stmt *row) {
    if (stats != nullptr) ++stats->storedFolders;
    const std::string storedPath = sqliteColumnString(row, 0);
    const auto path = storedPathFromDatabase(storedPath).lexically_normal();
    if (!path.empty()) {
      const auto [existing, inserted] = stored.emplace(
          path, StoredFolder{
                    .storedPath = storedPath,
                    .dateSeconds = sqlite3_column_int64(row, 1),
                    .addDateSeconds = sqlite3_column_int64(row, 2),
                });
      const auto parent = path.parent_path();
      if (inserted && parent != path) {
        storedChildren[parent].push_back(existing->first);
      }
    }
  };
  try {
    if (!roots.empty() &&
        !visitScopedRows(impl_->database(), "SELECT path, date, adddate FROM folder",
                         roots, rememberFolder, checkpoint)) {
      return false;
    }
  } catch (const std::runtime_error &error) {
    logSqlErrorText("selecting folder scan records", error.what());
    return false;
  }

  std::map<std::filesystem::path, const ChartFolderScanNode *> nodesByPath;
  std::map<std::filesystem::path, std::vector<std::filesystem::path>>
      children;
  for (const auto &node : nodes) {
    if (!canContinue()) {
      return false;
    }
    const auto path = std::filesystem::path(node.path).lexically_normal();
    if (path.empty()) {
      continue;
    }
    nodesByPath[path] = &node;
  }
  for (const auto &[path, _] : nodesByPath) {
    if (!canContinue()) {
      return false;
    }
    const auto parent = path.parent_path();
    if (parent != path && nodesByPath.contains(parent)) {
      children[parent].push_back(path);
    }
  }

  SqliteStatementHandle upsert;
  if (!prepareSqliteStatementLogged(
          impl_->database(),
          "INSERT INTO folder(path, date, adddate) VALUES (?, ?, ?) "
          "ON CONFLICT(path) DO UPDATE SET date = excluded.date, "
          "adddate = excluded.adddate",
          upsert, "preparing folder scan upsert", logSqlErrorText)) {
    return false;
  }
  SqliteStatementHandle erase;
  if (!prepareSqliteStatementLogged(
          impl_->database(), "DELETE FROM folder WHERE path = ?", erase,
          "preparing folder scan delete", logSqlErrorText)) {
    return false;
  }

  std::set<std::filesystem::path> deleted;
  const auto deleteSubtree = [&](const std::filesystem::path &root) {
    for (auto candidate = stored.lower_bound(root); candidate != stored.end();
         ++candidate) {
      if (!canContinue()) {
        return false;
      }
      if (stats != nullptr) ++stats->subtreeChecks;
      const auto &[path, record] = *candidate;
      if (path != root && !pathIsInsideDirectory(path, root)) {
        break;
      }
      if (deleted.contains(path)) {
        continue;
      }
      sqlite3_reset(erase.get());
      sqlite3_clear_bindings(erase.get());
      bindSqliteText(erase.get(), 1, record.storedPath);
      if (sqlite3_step(erase.get()) != SQLITE_DONE) {
        logSqlError("deleting missing folder scan record", impl_->database());
        return false;
      }
      impl_->noteFolderChanged(path);
      deleted.insert(path);
    }
    return true;
  };

  std::set<std::filesystem::path> processed;
  std::function<bool(const std::filesystem::path &, bool)> process;
  process = [&](const std::filesystem::path &path, bool updateFolder) {
    if (!canContinue()) {
      return false;
    }
    const auto node = nodesByPath.find(path);
    if (node == nodesByPath.end() || !processed.insert(path).second) {
      return true;
    }
    if (stats != nullptr) ++stats->visitedFolders;

    if (!node->second->containsBms) {
      for (const auto &child : children[path]) {
        bool updateChild = true;
        const auto existing = stored.find(child);
        if (existing != stored.end() && !deleted.contains(child)) {
          const auto childNode = nodesByPath.find(child);
          updateChild = childNode == nodesByPath.end() ||
                        existing->second.dateSeconds !=
                            childNode->second->dateSeconds;
        }
        if (!process(child, updateChild)) {
          return false;
        }
      }
    }

    if (updateFolder) {
      if (!canContinue()) {
        return false;
      }
      const auto existing = stored.find(path);
      const std::int64_t addDateSeconds =
          existing == stored.end() ||
                  existing->second.dateSeconds != node->second->dateSeconds
              ? impl_->addDateSeconds
              : existing->second.addDateSeconds;
      const bool valuesChanged =
          existing == stored.end() ||
          existing->second.dateSeconds != node->second->dateSeconds ||
          existing->second.addDateSeconds != addDateSeconds;
      sqlite3_reset(upsert.get());
      sqlite3_clear_bindings(upsert.get());
      bindSqliteText(upsert.get(), 1,
                     chart_storage_identity::StoredPathText(path));
      sqlite3_bind_int64(upsert.get(), 2, node->second->dateSeconds);
      sqlite3_bind_int64(upsert.get(), 3, addDateSeconds);
      if (sqlite3_step(upsert.get()) != SQLITE_DONE) {
        logSqlError("upserting folder scan record", impl_->database());
        return false;
      }
      impl_->noteFolderChanged(path, valuesChanged);
    }

    if (const auto existingChildren = storedChildren.find(path);
        existingChildren != storedChildren.end()) {
      for (const auto &candidate : existingChildren->second) {
        if (!canContinue()) {
          return false;
        }
        if (stats != nullptr) ++stats->childChecks;
        if (deleted.contains(candidate) || nodesByPath.contains(candidate)) {
          continue;
        }
        if (!deleteSubtree(candidate)) {
          return false;
        }
      }
    }
    return true;
  };

  for (const auto &root : roots) {
    if (!canContinue()) {
      return false;
    }
    const auto normalized = root.lexically_normal();
    if (nodesByPath.contains(normalized) && !process(normalized, true)) {
      return false;
    }
  }
  return canContinue();
}

std::optional<int> ChartRepository::Session::ScanBatch::CountChartsInArchive(
    const std::filesystem::path &path) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return std::nullopt;
  }
  // Archive chart rows are stored under the virtual path
  // archivePath/innerPath, normalized by StoredPathText the same way as the
  // archive path itself. Count them with a single bounded range scan on the
  // path PRIMARY KEY (path >= prefix AND path < upper) instead of a LIKE scan
  // that SQLite cannot index-seek.
  std::string prefix = chart_storage_identity::StoredPathText(path);
  prefix += std::filesystem::path::preferred_separator;
  const std::string upper = sqliteLexicographicSuccessor(prefix);

  std::string sql = "SELECT COUNT(*) FROM chart_meta WHERE path >= ? ";
  if (!upper.empty()) {
    sql += "AND path < ? ";
  }

  SqliteStatementHandle statement;
  if (!prepareSqliteStatementLogged(
          impl_->database(), sql, statement, "counting archive chart rows",
          logSqlErrorText)) {
    return std::nullopt;
  }
  int bindIndex = 1;
  bindSqliteText(statement.get(), bindIndex++, prefix);
  if (!upper.empty()) {
    bindSqliteText(statement.get(), bindIndex++, upper);
  }
  if (sqlite3_step(statement.get()) != SQLITE_ROW) {
    logSqlError("counting archive chart rows", impl_->database());
    return std::nullopt;
  }
  const int count = sqlite3_column_int(statement.get(), 0);
  if (sqlite3_step(statement.get()) != SQLITE_DONE) {
    logSqlError("counting archive chart rows", impl_->database());
    return std::nullopt;
  }
  return count;
}

bool ChartRepository::Session::ScanBatch::RecordCompletedArchive(
    const std::filesystem::path &archivePath, std::int64_t size,
    std::int64_t mtimeNs) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  return recordCompletedArchive(impl_->database(),
                                CompletedArchiveRecord{
                                    .path = archivePath,
                                    .size = size,
                                    .mtimeNs = mtimeNs,
                                });
}

bool ChartRepository::Session::ScanBatch::CheckpointAndContinue(
    const ChartScanCheckpoint &checkpoint) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed ||
      !upsertScanCheckpoint(impl_->database(), checkpoint) ||
      !impl_->commitTransaction()) {
    return false;
  }
  const bool transactionStarted = impl_->beginTransaction();
  impl_->ready = transactionStarted;
  return transactionStarted;
}

bool ChartRepository::Session::ScanBatch::SaveCheckpointInPlace(
    const ChartScanCheckpoint &checkpoint) {
  if (impl_ == nullptr || !impl_->ready || impl_->committed) {
    return false;
  }
  return upsertScanCheckpoint(impl_->database(), checkpoint);
}

bool ChartRepository::Session::ScanBatch::CommitForProgress() {
  if (impl_ == nullptr || !impl_->ready || impl_->committed ||
      !impl_->commitTransaction()) {
    return false;
  }
  const bool transactionStarted = impl_->beginTransaction();
  impl_->ready = transactionStarted;
  return transactionStarted;
}

bool ChartRepository::Session::ScanBatch::SetScanPending(
    std::span<const std::filesystem::path> roots, bool pending) {
  if (!impl_ || !impl_->ready || impl_->committed) return false;
  SqliteStatementHandle row;
  const char *sql = pending
      ? "INSERT OR IGNORE INTO chart_scan_pending(path) VALUES(?1)"
      : "DELETE FROM chart_scan_pending WHERE path=?1 OR (path>=?2 AND path<?3)";
  if (!prepareSqliteStatementLogged(impl_->database(), sql, row,
                                     "updating pending scan roots", logSqlErrorText)) return false;
  for (const auto &root : roots) {
    auto key = chart_storage_identity::StoredFolderPathText(root);
    if (key.empty()) continue;
    sqlite3_reset(row.get());
    if (!bindSqliteText(row.get(), 1, key)) return false;
    if (!pending) {
      if (key.back() != std::filesystem::path::preferred_separator)
        key += std::filesystem::path::preferred_separator;
      if (!bindSqliteText(row.get(), 2, key) ||
          !bindSqliteText(row.get(), 3, sqliteLexicographicSuccessor(key))) return false;
    }
    if (sqlite3_step(row.get()) != SQLITE_DONE) return false;
  }
  return true;
}

bool ChartRepository::Session::ScanBatch::CommitLibraryRefresh(
    std::span<const std::filesystem::path> unresolved) {
  if (!impl_ || !impl_->ready || impl_->committed ||
      !clearScanCheckpoint(impl_->database()) ||
      !executeSqliteLogged(impl_->database(), "DELETE FROM chart_scan_pending",
                           "clearing pending scan roots", logSqlErrorText) ||
      (!unresolved.empty() && !SetScanPending(unresolved, true)) ||
      !clearMetadataRebuildRequired(impl_->database()) || !Commit())
    return false;
  ++score_migration::completedScans;
  return true;
}

bool ChartRepository::Session::ScanBatch::Commit() {
  if (impl_ == nullptr || !impl_->ready || impl_->committed ||
      !impl_->commitTransaction()) {
    return false;
  }
  impl_->committed = true;
  impl_->ready = false;
  return true;
}

int ChartRepository::Session::ScanBatch::ChangedCount() const {
  return impl_ != nullptr ? impl_->changedCount : 0;
}

ChartScanSnapshot ChartRepository::Session::LoadScanSnapshot(
    ChartScanSnapshotLoad load, const std::vector<std::filesystem::path> &roots) {
  return loadScanSnapshot(impl_->database(), load, roots);
}

std::vector<ChartScanReconcileIdentity>
ChartRepository::Session::LoadScanReconcileIdentities(const std::vector<std::filesystem::path> &roots) {
  std::vector<ChartScanReconcileIdentity> identities;
  // Ordinary sources use (0, 0). IS NOT also matches legacy NULLs, as in
  // ensureSourcePreferenceUpdateStatement's conditional update.
  visitScopedRows(impl_->database(),
      "SELECT path, md5, sha256, has_document, "
      "source_priority IS NOT 0 OR source_archive_size IS NOT 0, preview, "
      "parser_generation, source_file_size, source_mtime_ns, explicit_preview, source_change_ns FROM chart_meta",
      roots, [&](sqlite3_stmt *row) {
        identities.push_back({
            .path = storedPathFromDatabase(sqliteColumnString(row, 0)),
            .md5 = normalizedHash(sqliteColumnString(row, 1)),
            .sha256 = normalizedHash(sqliteColumnString(row, 2)),
            .hasDocument = sqlite3_column_int(row, 3) != 0,
            .needsSourcePreferenceRefresh = sqlite3_column_int(row, 4) != 0,
            .preview = sqliteColumnString(row, 5),
            .file = {.parserGeneration = sqlite3_column_int(row, 6),
                     .explicitPreview = sqlite3_column_int(row, 9) != 0,
                     .size = sqlite3_column_int64(row, 7),
                     .mtimeNs = sqlite3_column_int64(row, 8),
                     .changeNs = sqlite3_column_int64(row, 10)},
        });
      });
  return identities;
}

std::optional<ChartRepository::Session::ScanBatch>
ChartRepository::Session::BeginScanBatch() {
  auto batchImpl = std::make_unique<ScanBatch::Impl>(impl_->storage);
  if (!batchImpl->ready) {
    return std::nullopt;
  }
  return ScanBatch(std::move(batchImpl));
}

bool ChartRepository::Session::ClearScanCheckpoint() {
  return clearScanCheckpoint(impl_->database());
}

bool ChartRepository::Session::ClearChartMetadataRebuildRequired() {
  if (!clearMetadataRebuildRequired(impl_->database())) return false;
  ++score_migration::completedScans;
  return true;
}
