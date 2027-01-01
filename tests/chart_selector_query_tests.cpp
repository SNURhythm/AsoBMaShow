#include "../src/repositories/ChartRepository.h"
#include "../src/repositories/ScoreRepository.h"
#include "../src/repositories/SqliteRAII.h"
#include "../src/music_select/MusicSelectRepositoryProjection.h"
#include "../src/music_select/MusicSelectSongIndex.h"
#include "../src/scene/play/GameplayGaugeTypes.h"
#include "RepositorySqliteTestSupport.h"

#include <array>
#include <cassert>
#include <chrono>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

sqlite3 **openingSession = nullptr;

int captureConnection(sqlite3 *database, char **, const sqlite3_api_routines *) {
  if (openingSession) *openingSession = database;
  return SQLITE_OK;
}

struct QueryTrace {
  std::vector<std::string> statements;
  std::size_t richRows = 0;
  std::size_t rows = 0;
  int maximumColumns = 0;
  int sorts = 0;
  int vmSteps = 0;
  std::stop_source *cancel = nullptr;

  static int callback(unsigned mask, void *context, void *statement, void *) {
    auto &trace = *static_cast<QueryTrace *>(context);
    auto *prepared = static_cast<sqlite3_stmt *>(statement);
    // SQLite can trace internal schema statements with no original SQL text.
    const char *sql = sqlite3_sql(prepared);
    if (!sql) return 0;
    if (mask == SQLITE_TRACE_STMT) {
      char *expanded = sqlite3_expanded_sql(prepared);
      if (expanded) trace.statements.emplace_back(expanded);
      sqlite3_free(expanded);
      if (trace.cancel) trace.cancel->request_stop();
    }
    if (mask == SQLITE_TRACE_ROW) {
      ++trace.rows;
      // Schema introspection (e.g. six-column table_info) is not chart hydration.
      if (std::string_view(sql).starts_with("PRAGMA")) return 0;
      const int columns = sqlite3_column_count(prepared);
      trace.maximumColumns = std::max(trace.maximumColumns, columns);
      if (columns >= 29) ++trace.richRows;
    }
    if (mask == SQLITE_TRACE_PROFILE) {
      trace.sorts += sqlite3_stmt_status(prepared, SQLITE_STMTSTATUS_SORT, 0);
      trace.vmSteps += sqlite3_stmt_status(prepared, SQLITE_STMTSTATUS_VM_STEP, 0);
    }
    return 0;
  }
};

struct Fixture {
  std::filesystem::path root = std::filesystem::temp_directory_path() /
      ("selector-sql-" + std::to_string(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  ChartRepository repository{root / "charts.db"};
  std::optional<ScoreRepository> scores{std::in_place, root / "score.db"};
  std::optional<ChartRepository::Session> session;
  repository_test::Database database;
  sqlite3 *sessionDatabase = nullptr;

  Fixture() {
    std::filesystem::create_directories(root);
    assert(repository.EnsureReady());
    scores->SetChartDatabasePath(repository.DatabasePath());
    assert(scores->EnsureSchema());
    reopen();
    std::string error;
    database = repository_test::openDatabase(root / "charts.db", error);
    assert(database);
  }

  void reopen() {
    session.reset();
    openingSession = &sessionDatabase;
    assert(sqlite3_auto_extension(reinterpret_cast<void (*)()>(captureConnection)) == SQLITE_OK);
    session = repository.OpenSession(&*scores);
    sqlite3_cancel_auto_extension(reinterpret_cast<void (*)()>(captureConnection));
    openingSession = nullptr;
    assert(session && sessionDatabase);
  }

  void trace(QueryTrace *trace) {
    sqlite3_trace_v2(sessionDatabase,
        trace ? SQLITE_TRACE_STMT | SQLITE_TRACE_ROW | SQLITE_TRACE_PROFILE : 0,
        trace ? QueryTrace::callback : nullptr, trace);
  }

  ~Fixture() {
    database.reset();
    session.reset();
    scores.reset();
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
  }

  void execute(const std::string &sql) {
    const auto error = executeSqlite(database.get(), sql.c_str());
    if (error) throw std::runtime_error(*error);
  }

  std::string sqlRoot() const {
    auto text = fspath_to_utf8(root);
    std::ranges::replace(text, '\\', '/');
    std::size_t position = 0;
    while ((position = text.find('\'', position)) != std::string::npos) {
      text.insert(position, 1, '\'');
      position += 2;
    }
    return text;
  }

  void seed(int count) {
    execute("WITH RECURSIVE numbers(value) AS (SELECT 0 UNION ALL SELECT "
            "value + 1 FROM numbers WHERE value + 1 < " +
            std::to_string(count) + ") INSERT INTO chart_meta "
            "(path,folder,sha256,md5,title,artist,difficulty,level,keys,"
            "total_notes,total_long_notes,total_scratch_notes,"
            "total_backspin_notes,ln_mode,min_bpm,max_bpm,length,"
            "has_scroll_change,has_bpm_stop) SELECT '" + sqlRoot() +
            "/songs/' || CASE WHEN value % 3 = 0 THEN 'nested/' ELSE '' END || "
            "printf('%06d.bms',value), '" + sqlRoot() +
            "/songs' || CASE WHEN value % 3 = 0 THEN '/nested' ELSE '' END, "
            "printf('%064x',value / 2),printf('%032x',value),"
            "CASE WHEN value % 2 = 0 THEN 'a' ELSE 'A' END || "
            "printf('%06d',value / 5), printf('artist%d',value % 7),"
            "value % 6,value % 12,CASE value % 9 WHEN 0 THEN 7 WHEN 1 THEN 14 "
            "WHEN 2 THEN 9 WHEN 3 THEN 5 WHEN 4 THEN 10 WHEN 5 THEN 24 "
            "WHEN 6 THEN 48 ELSE 0 END, "
            "CASE value % 8 WHEN 0 THEN 249 WHEN 1 THEN 250 WHEN 2 THEN 600 "
            "WHEN 3 THEN 1000 WHEN 4 THEN 2000 ELSE value % 3000 END, "
            "value % 41,value % 101,value % 13,value % 4,120,"
            "120 + value % 3,1000000 * (value % 13),value % 11 = 0,"
            "value % 17 = 0 FROM numbers");
  }

  ChartSelectorQuery query() const {
    return {.recursiveFolder = root / "songs"};
  }
};

template <typename Callable> void expectFailure(Callable callable) {
  bool failed = false;
  try { callable(); } catch (const std::runtime_error &) { failed = true; }
  assert(failed);
}

void compareWithIndex(Fixture &fixture, ChartSelectorQuery query) {
  MusicSelectSongIndex reference("test");
  ChartMetaQuery raw;
  if (!query.recursiveFolder.empty() || query.keyword.empty()) {
    raw.recursiveFolder = query.recursiveFolder;
  }
  raw.keyword = query.keyword;
  raw.rawSongData = true;
  std::vector<ChartMetaRecord> records;
  fixture.session->QueryChartMeta(raw, records);
  for (const auto &record : records) {
    const auto score = query.best
        ? query.best->bestFor(record.meta, query.selectedLongNoteMode) : std::nullopt;
    reference.add(record, score,
        query.clears ? query.clears->bestRankFor(record.meta,
                                                query.selectedLongNoteMode)
                     : score ? score->clearType : kNoClearTypeRank);
  }
  reference.finish();
  const auto resolved = reference.configure(query.modeFilter,
      query.difficultyFilter, query.sortId);
  const auto count = fixture.session->ResolveChartSelectorQuery(query);
  assert(count == reference.size());
  assert(query.modeFilter == resolved.first);
  assert(query.difficultyFilter == resolved.second);
  for (std::size_t offset = 0; offset < count; offset += 7) {
    const auto page = fixture.session->SelectChartSelectorPage(query, offset, 7);
    assert(page.size() == std::min<std::size_t>(7, count - offset));
    for (std::size_t index = 0; index < page.size(); ++index) {
      if (page[index].meta.BmsPath != reference.pathAt(offset + index)) {
        std::cerr << query.sortId << " " << query.modeFilter << " "
                  << query.difficultyFilter << " offset=" << offset + index
                  << " expected=" << reference.pathAt(offset + index)
                  << " actual=" << page[index].meta.BmsPath << '\n';
        assert(false);
      }
    }
  }
  if (count) {
    for (const auto position : {std::size_t{0}, count / 2, count - 1}) {
      const auto identity = reference.idAt(position).value.substr(5);
      assert(fixture.session->FindChartSelectorIndex(query, identity) == position);
    }
  }
  assert(!fixture.session->FindChartSelectorIndex(query, "sha256:missing"));
  assert(fixture.session->SelectChartSelectorPage(query, count, 7).empty());
  assert(fixture.session->SelectChartSelectorPage(query, 0, 0).empty());
}

void scoreFilteredRandomQueries() {
  Fixture fixture;
  fixture.seed(8); // Four chart identities, each present at two paths.
  fixture.execute("UPDATE chart_meta SET keys=7,total_notes=500,ln_mode=0,"
                  "total_long_notes=0,total_backspin_notes=0");
  const auto hash = [](int value) { return std::string(63, '0') + std::to_string(value); };
  auto best = std::make_shared<ScoreBestCache>();
  auto clears = std::make_shared<ScoreClearRankCache>();
  best->scoreBySha256[hash(1)].snapshots[0] = ScoreBestSnapshot{.playCount = 2};
  best->scoreBySha256[hash(2)].snapshots[0] = ScoreBestSnapshot{.playCount = 3};
  best->scoreBySha256[hash(3)].snapshots[0] = ScoreBestSnapshot{
      .playCount = 0, .clearType = kNoClearTypeRank};
  clears->rankBySha256[hash(1)].ranks[0] = kClearTypeFailedRank;
  clears->rankBySha256[hash(2)].ranks[0] = kClearTypeNormalClearRank;
  auto query = fixture.query();
  query.best = best;
  query.clears = clears;
  assert(fixture.session->ResolveChartSelectorQuery(query) == 4);
  QueryTrace trace;
  fixture.trace(&trace);
  assert((fixture.session->CountChartSelectorRandomCandidates(query) ==
          std::array<std::size_t, 3>{4, 2, 1}));
  assert(trace.richRows == 0 && trace.maximumColumns <= 3);
  trace = {};
  const auto failed = fixture.session->SelectChartSelectorRandomCandidate(
      query, ChartSelectorRandomFilter::Failed, 0);
  assert(failed && failed->meta.SHA256 == hash(1));
  assert(trace.richRows == 1 && trace.sorts == 0);
  std::vector<std::string> unplayed;
  for (std::size_t i = 0; i < 2; ++i) {
    const auto record = fixture.session->SelectChartSelectorRandomCandidate(
        query, ChartSelectorRandomFilter::NoPlay, i);
    assert(record);
    unplayed.push_back(record->meta.SHA256);
  }
  std::ranges::sort(unplayed);
  assert((unplayed == std::vector<std::string>{hash(0), hash(3)}));
  assert(!fixture.session->SelectChartSelectorRandomCandidate(
      query, ChartSelectorRandomFilter::Failed, 1));
  fixture.trace(nullptr);
  std::stop_source stop;
  stop.request_stop();
  expectFailure([&] { fixture.session->CountChartSelectorRandomCandidates(query, stop.get_token()); });
  expectFailure([&] { fixture.session->SelectChartSelectorRandomCandidate(
      query, ChartSelectorRandomFilter::NoPlay, 0, stop.get_token()); });
  fixture.execute("UPDATE chart_meta SET keys=14 WHERE sha256='" + hash(1) + "'");
  expectFailure([&] { fixture.session->CountChartSelectorRandomCandidates(query); });
  expectFailure([&] { fixture.session->SelectChartSelectorRandomCandidate(
      query, ChartSelectorRandomFilter::Failed, 0); });
  query.modeFilter = "7KEY";
  assert(fixture.session->ResolveChartSelectorQuery(query) == 3);
  assert((fixture.session->CountChartSelectorRandomCandidates(query) ==
          std::array<std::size_t, 3>{3, 2, 0}));
  // Undefined LN charts use the active LN mode, retaining legacy-LN fallback.
  fixture.execute("UPDATE chart_meta SET total_long_notes=1");
  best->scoreBySha256[hash(0)].snapshots[1] = ScoreBestSnapshot{.playCount = 1};
  clears->rankBySha256[hash(0)].ranks[1] = kClearTypeFailedRank;
  best->scoreBySha256[hash(1)].snapshots[1] = ScoreBestSnapshot{.playCount = 1};
  clears->rankBySha256[hash(1)].ranks[1] = kClearTypeNormalClearRank;
  query.modeFilter = "ALL";
  query.selectedLongNoteMode = 1;
  assert(fixture.session->ResolveChartSelectorQuery(query) == 4);
  assert((fixture.session->CountChartSelectorRandomCandidates(query) ==
          std::array<std::size_t, 3>{4, 1, 1}));
  assert(fixture.session->SelectChartSelectorRandomCandidate(
      query, ChartSelectorRandomFilter::Failed, 0)->meta.SHA256 == hash(0));
}

void builtInKeyModeQueries() {
  Fixture fixture;
  fixture.seed(26);
  fixture.execute("UPDATE chart_meta SET sha256=md5 || md5,subtitle='',sub_artist='',genre=''");
  constexpr std::array modes{4, -5, 5, 6, -7, 7, 8, 9, 10, 14, 24, 48, 99};
  for (std::size_t i = 0; i < modes.size(); ++i) {
    for (int copy = 0; copy < 2; ++copy) {
      const int mode = modes[i];
      fixture.execute("UPDATE chart_meta SET keys=" + std::to_string(std::abs(mode)) +
          ",total_scratch_notes=" + std::to_string((mode == 5 || mode == 7) && !copy) +
          ",total_backspin_notes=" + std::to_string((mode == 5 || mode == 7) && copy) +
          " WHERE md5=printf('%032x'," + std::to_string(2 * i + copy) + ")");
    }
  }
  fixture.execute("UPDATE chart_meta SET total_scratch_notes=NULL,total_backspin_notes=NULL "
                  "WHERE md5=printf('%032x',2)");
  const auto check = [&](ChartMetaQuery query, int expected) {
    std::vector<ChartMetaRecord> rows;
    fixture.session->QueryChartMeta(query, rows);
    if (static_cast<int>(rows.size()) != expected) {
      std::cerr << "Key-mode query " << query.keyMode.value_or(0)
                << " table " << query.tableId << " expected " << expected
                << " rows, got " << rows.size() << '\n';
    }
    assert(static_cast<int>(rows.size()) == expected);
    assert(fixture.session->CountChartMeta(query) == expected);
    for (int i = 0; i < expected; ++i) {
      const auto &meta = rows[i].meta;
      if (query.keyMode) {
        const bool scratch = meta.TotalScratchNotes > 0 || meta.TotalBackSpinNotes > 0;
        const int category = (meta.KeyMode == 5 || meta.KeyMode == 7) && !scratch
                                 ? -meta.KeyMode : meta.KeyMode;
        assert(category == *query.keyMode);
      }
      if (!rows[i].unavailable) {
        assert(fixture.session->FindChartMetaIndex(query, meta.BmsPath) == i);
      }
    }
    const auto indices = fixture.session->RandomChartMetaIndices(query, {}, {});
    assert((indices[0] >= 0) == (expected >= 2));
    assert((indices[1] >= 0) == (expected >= 1));
    assert(indices[2] == -1);
    for (const int index : indices) assert(index < expected);
    if (expected > 1) {
      query.limit = 1; query.offset = 1;
      std::vector<ChartMetaRecord> page;
      fixture.session->QueryChartMeta(query, page);
      assert(page.size() == 1 && page.front().meta.BmsPath == rows[1].meta.BmsPath);
    }
  };
  check({}, 26); // All includes modes outside the named categories too.
  for (const int mode : modes) check({.keyMode = mode}, 2);
  check({.keyword = "artist0", .bpmMin = 120, .bpmMax = 122, .keyMode = 4,
         .recursiveFolder = fixture.root / "songs"}, 1);
  check({.keyMode = 4, .exactFolder = fixture.root / "songs"}, 1);
  check({.keyMode = 4, .favoritesOnly = true}, 0);
  fixture.execute("INSERT INTO difficulty_tables(id,name,symbol) VALUES(1,'Keys','K');"
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,title,sort_order) "
      "SELECT 1,'1',sha256,title,MIN(rowid) FROM chart_meta GROUP BY sha256;"
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,title,sort_order) "
      "VALUES(1,'1','missing','Unavailable',99)");
  for (const int mode : modes) check({.tableId = 1, .keyMode = mode}, 2);
  assert(fixture.session->CountChartMeta({.tableId = 1}) == 27);
  fixture.execute("INSERT INTO difficulty_courses(id,table_id,name,course_key) "
      "VALUES(1,1,'Course','keys');"
      "INSERT INTO difficulty_course_entries(course_id,sha256,sort_order) "
      "SELECT 1,sha256,rowid FROM chart_meta");
  const ChartMetaQuery courseQuery{.courseId = 1, .keyMode = 5};
  std::vector<ChartMetaRecord> stages;
  fixture.session->QueryChartMeta(courseQuery, stages);
  assert(stages.size() == 2 && fixture.session->CountChartMeta(courseQuery) == 2);
  for (const auto &stage : stages) {
    assert(stage.meta.KeyMode == 5);
    assert(stage.meta.TotalScratchNotes > 0 || stage.meta.TotalBackSpinNotes > 0);
  }
  for (const auto sort : {ChartRecordSortCriterion::Title, ChartRecordSortCriterion::Rate}) {
    ChartMetaQuery sortedCourse = courseQuery;
    sortedCourse.sortCriterion = sort;
    stages.clear();
    fixture.session->QueryChartMeta(sortedCourse, stages);
    QueryTrace trace;
    fixture.trace(&trace);
    for (std::size_t i = 0; i < stages.size(); ++i) {
      assert(fixture.session->FindChartMetaIndex(sortedCourse, stages[i].meta.BmsPath) ==
             static_cast<int>(i));
    }
    fixture.trace(nullptr);
    assert(trace.richRows == 0);
  }
}

void missingChartSelectionAcrossIndexing() {
  Fixture fixture;
  fixture.execute("INSERT INTO difficulty_tables(id,name,symbol) VALUES(1,'Selection','S');"
      "INSERT INTO difficulty_table_entries(table_id,level,md5,title,sort_order) VALUES"
      "(1,'1',printf('%032x',1),'Same title',1),(1,'1',printf('%032x',2),'Same title',2),"
      "(1,'1',printf('%032x',3),'Same title',3);"
      "INSERT INTO difficulty_courses(id,table_id,name,course_key) VALUES(1,1,'Course','test');"
      "INSERT INTO difficulty_course_entries(course_id,md5,sort_order) "
      "SELECT 1,md5,sort_order FROM difficulty_table_entries");
  const auto hash = [](int value) { return std::string(31,'0') + std::to_string(value); };
  const auto check = [&](ChartMetaQuery query) {
    std::vector<ChartMetaRecord> rows;
    fixture.session->QueryChartMeta(query, rows);
    assert(rows.size() == 3);
    query.offset = 10;
    query.limit = 1;
    QueryTrace trace;
    fixture.trace(&trace);
    for (int i = 0; i < 3; ++i) {
      assert(fixture.session->FindDifficultyEntryIndex(query, rows[i].meta.MD5) == i);
    }
    fixture.trace(nullptr);
    assert(trace.richRows == 0);
  };
  const ChartMetaQuery table{.tableId = 1, .tableLevel = "1"};
  check(table);
  assert(fixture.session->FindDifficultyEntryIndex(table, hash(3)) == 2);
  fixture.execute("INSERT INTO chart_meta(path,folder,sha256,md5,title) VALUES"
      "('songs/new.bms','songs',printf('%064x',3),printf('%032x',3),'Installed')");
  assert(fixture.session->FindDifficultyEntryIndex(table, hash(3)) == 0);
  assert(fixture.session->FindDifficultyEntryIndex(table, hash(2)) == 2);
  assert(fixture.session->FindDifficultyEntryIndex(table, std::string(63,'0')+"3") == 0);
  assert(fixture.session->FindDifficultyEntryIndex({.keyword="Same", .tableId=1}, hash(3)) == -1);
  assert(fixture.session->FindDifficultyEntryIndex(table, "") == -1);
  assert(fixture.session->FindDifficultyEntryIndex(table, "Same title") == -1);
  assert(fixture.session->FindDifficultyEntryIndex({}, hash(3)) == -1);
  for (auto sort : {ChartRecordSortCriterion::Default, ChartRecordSortCriterion::Title,
                    ChartRecordSortCriterion::Rate, ChartRecordSortCriterion::ClearMark}) {
    check({.tableId = 1, .sortCriterion = sort});
    check({.courseId = 1, .sortCriterion = sort});
  }
}

void builtInRandomQueries() {
  Fixture fixture;
  fixture.seed(8);
  fixture.execute("UPDATE chart_meta SET ln_mode=0,total_long_notes=0,total_backspin_notes=0");
  const auto hash = [](int value) { return std::string(63, '0') + std::to_string(value); };
  ScoreBestCache best;
  ScoreClearRankCache clears;
  best.scoreBySha256[hash(1)].snapshots[0] = ScoreBestSnapshot{.playCount = 2};
  best.scoreBySha256[hash(2)].snapshots[0] = ScoreBestSnapshot{.playCount = 3};
  clears.rankBySha256[hash(1)].ranks[0] = kClearTypeFailedRank;
  clears.rankBySha256[hash(2)].ranks[0] = kClearTypeNormalClearRank;
  const auto check = [&](ChartMetaQuery query) {
    std::vector<ChartMetaRecord> rows;
    fixture.session->QueryChartMeta(query, rows);
    std::array<int, 3> eligible{};
    for (const auto &row : rows) {
      if (row.unavailable || row.solidArchive || row.meta.BmsPath.empty()) continue;
      const auto score = best.bestFor(row.meta, query.selectedLongNoteMode);
      ++eligible[0];
      eligible[1] += !score || !score->playCount;
      eligible[2] += clears.bestRankFor(row.meta, query.selectedLongNoteMode) == kClearTypeFailedRank;
    }
    QueryTrace trace;
    fixture.trace(&trace);
    query.limit = 1; query.offset = 1000; // Random covers the filtered list, not a page.
    const auto picked = fixture.session->RandomChartMetaIndices(query, best, clears);
    fixture.trace(nullptr);
    assert(trace.richRows == 0 && trace.maximumColumns <= 5);
    trace = {};
    fixture.trace(&trace);
    const auto available = fixture.session->RandomChartMetaAvailability(query, best, clears);
    fixture.trace(nullptr);
    assert(trace.richRows == 0 && trace.maximumColumns <= 5);
    if (!query.tableId) assert(trace.sorts == 0);
    for (int category = 0; category < 3; ++category) {
      assert(available[category] == (eligible[category] >= (category == 0 ? 2 : 1)));
    }
    // Compare against actual visible rows, including missing table positions and
    // repeated identities. FindChartMetaIndex returns the first matching path.
    for (std::size_t i = 0; i < rows.size(); ++i) {
      if (rows[i].meta.BmsPath.empty()) continue;
      std::size_t first = 0;
      while (rows[first].meta.BmsPath != rows[i].meta.BmsPath) ++first;
      trace = {};
      fixture.trace(&trace);
      assert(fixture.session->FindChartMetaIndex(query, rows[i].meta.BmsPath) ==
             static_cast<int>(first));
      fixture.trace(nullptr);
      assert(trace.richRows == 0);
    }
    trace = {};
    fixture.trace(&trace);
    assert(fixture.session->FindChartMetaIndex(query, fixture.root / "absent.bms") == -1);
    fixture.trace(nullptr);
    assert(trace.richRows == 0);

    for (int category = 0; category < 3; ++category) {
      assert((picked[category] >= 0) == (eligible[category] >= (category == 0 ? 2 : 1)));
      if (picked[category] < 0) continue;
      assert(picked[category] < static_cast<int>(rows.size()));
      const auto &row = rows[picked[category]];
      assert(!row.unavailable && !row.solidArchive && !row.meta.BmsPath.empty());
      const auto score = best.bestFor(row.meta, query.selectedLongNoteMode);
      if (category == 1) assert(!score || !score->playCount);
      if (category == 2) assert(clears.bestRankFor(row.meta, query.selectedLongNoteMode) == kClearTypeFailedRank);
    }
  };
  check({});
  check({.keyword = "artist2"});
  check({.keyword = "no matches"});
  check({.bpmMin = 121, .bpmMax = 122});
  check({.exactFolder = fixture.root / "songs/nested"});
  check({.recursiveFolder = fixture.root / "songs/nested"});
  check({.sortCriterion = ChartRecordSortCriterion::Title,
         .sortDirection = ChartRecordSortDirection::Descending});
  check({.sortCriterion = ChartRecordSortCriterion::MaxBpm});
  for (const auto sort : {ChartRecordSortCriterion::Title, ChartRecordSortCriterion::MinBpm,
                         ChartRecordSortCriterion::MainBpm, ChartRecordSortCriterion::Difficulty,
                         ChartRecordSortCriterion::ClearMark, ChartRecordSortCriterion::Rate}) {
    for (const auto direction : {ChartRecordSortDirection::Ascending,
                                 ChartRecordSortDirection::Descending}) {
      check({.sortCriterion = sort, .sortDirection = direction});
    }
  }
  // Eight physical rows collapse to four preferred identities. Split them into
  // two No Play and two Failed identities, so any first three unordered rows
  // meet every threshold while leaving at least one candidate unread.
  const auto candidateCount = fixture.session->CountChartMeta({});
  assert(candidateCount == 4);
  auto earlyExitClears = clears;
  earlyExitClears.rankBySha256[hash(2)].ranks[0] = kClearTypeFailedRank;
  QueryTrace availabilityTrace;
  fixture.trace(&availabilityTrace);
  const auto available = fixture.session->RandomChartMetaAvailability({}, best, earlyExitClears);
  fixture.trace(nullptr);
  assert((available == std::array<bool, 3>{true, true, true}));
  assert(availabilityTrace.rows >= 2 && availabilityTrace.rows <= 3);
  assert(availabilityTrace.rows < static_cast<std::size_t>(candidateCount));
  assert(availabilityTrace.richRows == 0 && availabilityTrace.maximumColumns <= 5);
  assert(availabilityTrace.sorts == 0);

  check({.clearMarkFilter = true, .clearMarkRank = kNoClearTypeRank});
  check({.scoreRank = "F"});
  check({.sortCriterion = ChartRecordSortCriterion::ClearMark});
  check({.sortCriterion = ChartRecordSortCriterion::Rate});
  assert(fixture.session->SetFavorite(fixture.session->SelectChartSelectorPage(
      fixture.query(), 0, 1).front().meta, true));
  check({.favoritesOnly = true});
  fixture.execute("INSERT INTO difficulty_tables(id,name,symbol) VALUES(1,'Test','T');"
      "INSERT INTO difficulty_table_entries(table_id,level,sha256,title,sort_order) VALUES"
      "(1,'1',printf('%064x',1),'Failed',1),(1,'2',printf('%064x',2),'Clear',2),"
      "(1,'1','missing','Unavailable',0)");
  check({.tableId = 1});
  check({.tableId = 1, .tableLevel = "1"});
  check({.tableId = 1, .difficultyMinLevel = "2", .difficultyMaxLevel = "2"});
  check({.tableId = 1, .sortCriterion = ChartRecordSortCriterion::Title});
  check({.tableId = 1, .clearMarkFilter = true, .clearMarkRank = kNoClearTypeRank});
  check({.tableId = 1, .scoreRank = "F"});
  check({.tableId = 1, .sortCriterion = ChartRecordSortCriterion::Rate});
  check({.tableId = 1, .sortCriterion = ChartRecordSortCriterion::Difficulty});
  fixture.execute("INSERT INTO difficulty_table_entries(table_id,level,sha256,title,sort_order) "
      "VALUES(1,'4',printf('%064x',1),'Repeated chart',4)");
  check({.tableId = 1, .sortCriterion = ChartRecordSortCriterion::Title,
         .sortDirection = ChartRecordSortDirection::Ascending});
  fixture.execute("UPDATE chart_meta SET ln_mode=0,total_long_notes=1");
  check({.selectedLongNoteMode = 2});
  check({.tableId = 1, .sortCriterion = ChartRecordSortCriterion::ClearMark,
         .selectedLongNoteMode = 2});

  fixture.execute("UPDATE chart_meta SET total_long_notes=0");
  best.scoreBySha256[hash(9)].snapshots[0] = ScoreBestSnapshot{.playCount = 1};
  clears.rankBySha256[hash(9)].ranks[0] = kClearTypeFailedRank;
  fixture.execute("INSERT INTO difficulty_table_entries(table_id,level,sha256,md5,title,sort_order) "
      "VALUES(1,'3',printf('%064x',9),printf('%032x',4),'MD5 fallback',4)");
  check({.tableId = 1, .tableLevel = "3"});
  assert((fixture.session->RandomChartMetaIndices(
      {.solidArchivesOnly = true}, best, clears) == std::array<int, 3>{-1, -1, -1}));
  assert((fixture.session->RandomChartMetaIndices(
      {.coursesOnly = true}, best, clears) == std::array<int, 3>{-1, -1, -1}));
  std::stop_source stop;
  stop.request_stop();
  expectFailure([&] { fixture.session->RandomChartMetaIndices({}, best, clears, stop.get_token()); });
  expectFailure([&] { fixture.session->RandomChartMetaAvailability({}, best, clears, stop.get_token()); });
  assert((fixture.session->RandomChartMetaAvailability(
      {.solidArchivesOnly = true}, best, clears) == std::array<bool, 3>{}));
  assert((fixture.session->RandomChartMetaAvailability(
      {.coursesOnly = true}, best, clears) == std::array<bool, 3>{}));

}

void differentialQueries() {
  Fixture fixture;
  fixture.seed(200);
  fixture.execute("UPDATE chart_meta SET sha256 = '' WHERE md5 IN "
                  "(printf('%032x',0),printf('%032x',2))");
  fixture.execute("UPDATE chart_meta SET sha256 = 'ABC' WHERE md5 = printf('%032x',4)");
  fixture.execute("UPDATE chart_meta SET sha256 = 'abc' WHERE md5 = printf('%032x',6)");
  fixture.execute("UPDATE chart_meta SET folder = NULL WHERE md5 = printf('%032x',8)");
  fixture.execute("UPDATE chart_meta SET folder = replace(folder,'/','\\') "
                  "WHERE md5 = printf('%032x',10)");
  fixture.execute("INSERT INTO review(sha256,favorite) SELECT sha256,4 "
                  "FROM chart_meta WHERE md5 = printf('%032x',12)");
  auto best = std::make_shared<ScoreBestCache>();
  auto clears = std::make_shared<ScoreClearRankCache>();
  ChartMetaQuery all;
  all.recursiveFolder = fixture.root / "songs";
  all.rawSongData = true;
  std::vector<ChartMetaRecord> records;
  fixture.session->QueryChartMeta(all, records);
  constexpr std::array clearTypes{
      kNoClearTypeRank, kClearTypeFailedRank, kClearTypeLightAssistedEasyClearRank,
      kLegacyLightAssistedEasyClearRank, kClearTypeAssistedEasyClearRank,
      kClearTypeEasyClearRank, kClearTypeNormalClearRank, kClearTypeHardClearRank,
      kClearTypeExHardClearRank, kClearTypeFullComboRank, kClearTypePerfectRank,
      kClearTypeMaxRank};
  for (std::size_t index = 0; index < records.size(); index += 3) {
    for (int mode = 0; mode < 4; ++mode) {
      ScoreBestSnapshot score;
      score.score = static_cast<int>(index * 2 + mode);
      score.maxScore = index % 5 == 0 ? 1 : 1001;
      if (index % 7 != 0) score.averageJudgeMicros = static_cast<int>(index % 13) - 6;
      if (index % 11 != 0) score.badPoints = index % 17;
      score.lastPlayedUnixSeconds = index % 19;
      score.clearType = clearTypes[(index / 3) % clearTypes.size()];
      if (!(mode == 2 && index % 5 == 0) && !(mode == 1 && index % 7 == 0)) {
        best->scoreBySha256[records[index].meta.SHA256].snapshots[mode] = score;
      }
      if (!(mode == 2 && index % 7 == 0)) {
        clears->rankBySha256[records[index].meta.SHA256].ranks[mode] = score.clearType;
      }
    }
  }
  for (const auto sort : {"TITLE", "ARTIST", "BPM", "LENGTH", "LEVEL",
                          "CLEAR", "SCORE", "MISSCOUNT", "DURATION",
                          "LASTUPDATE", "RIVALCOMPARE_CLEAR",
                          "RIVALCOMPARE_SCORE", "unknown"}) {
    auto query = fixture.query();
    query.sortId = sort;
    query.best = best;
    query.clears = clears;
    for (int mode = 0; mode < 4; ++mode) {
      query.selectedLongNoteMode = mode;
      compareWithIndex(fixture, query);
    }
    query.clears.reset();
    compareWithIndex(fixture, query);
  }
  for (const auto mode : {"ALL", "7KEY", "14KEY", "9KEY", "5KEY",
                          "10KEY", "24KEY", "48KEY", "SINGLE", "DOUBLE",
                          "invalid"}) {
    for (const auto difficulty : {"ALL", "BEGINNER", "NORMAL", "HYPER",
        "ANOTHER", "INSANE", "SCRATCH CHART", "LONG NOTE CHART",
        "SPEED CHANGE CHART", "invalid"}) {
      auto query = fixture.query();
      query.modeFilter = mode;
      query.difficultyFilter = difficulty;
      compareWithIndex(fixture, query);
    }
  }
  fixture.execute("UPDATE chart_meta SET keys=7,total_notes=500,"
                  "total_long_notes=0,total_backspin_notes=0,total_scratch_notes=0,"
                  "min_bpm=120,max_bpm=120,has_scroll_change=0,has_bpm_stop=0");
  auto fallback = fixture.query();
  fallback.modeFilter = "14KEY";
  fallback.difficultyFilter = "INSANE";
  compareWithIndex(fixture, fallback);
  fixture.execute("INSERT OR REPLACE INTO review(sha256,favorite) "
                  "SELECT DISTINCT sha256,8 FROM chart_meta");
  compareWithIndex(fixture, fallback);
  fixture.execute("DELETE FROM chart_meta");
  compareWithIndex(fixture, fallback);
}

void durationOverflowCompatibility() {
  Fixture fixture;
  fixture.seed(30);
  fixture.execute("UPDATE chart_meta SET total_long_notes=0,total_backspin_notes=0");
  auto best = std::make_shared<ScoreBestCache>();
  auto query = fixture.query();
  query.best = best;
  query.sortId = "DURATION";
  auto resolved = query;
  resolved.best = std::make_shared<const ScoreBestCache>();
  QueryTrace trace;
  fixture.trace(&trace);
  assert(fixture.session->ResolveChartSelectorQuery(resolved) > 0);
  fixture.session->SelectChartSelectorPage(resolved, 0, 3);
  fixture.session->SelectChartSelectorPage(resolved, 3, 3);
  fixture.session->FindChartSelectorIndex(resolved, "sha256:missing");
  const auto ranges = [&] {
    return std::ranges::count_if(trace.statements, [](const auto &text) {
      return text.starts_with("SELECT MIN(selector_score(");
    });
  };
  assert(ranges() == 1);
  auto changed = resolved;
  ++changed.selectedLongNoteMode;
  fixture.session->SelectChartSelectorPage(changed, 0, 3);
  changed = resolved;
  changed.includeHidden = !changed.includeHidden;
  fixture.session->SelectChartSelectorPage(changed, 0, 3);
  assert(ranges() == 3);
  fixture.trace(nullptr);
  std::vector<ChartMetaRecord> records;
  ChartMetaQuery raw;
  raw.recursiveFolder = query.recursiveFolder;
  raw.rawSongData = true;
  fixture.session->QueryChartMeta(raw, records);
  const std::array<std::int64_t, 6> values{
      0, 1, std::numeric_limits<std::int32_t>::max(),
      static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1,
      std::numeric_limits<std::int64_t>::min(),
      std::numeric_limits<std::int64_t>::max()};
  for (std::size_t index = 0; index < records.size(); ++index) {
    ScoreBestSnapshot score;
    if (index % 7) score.averageJudgeMicros = values[index % values.size()];
    best->scoreBySha256[records[index].meta.SHA256].snapshots[0] = score;
  }
  auto expectCompatibility = [](auto callable) {
    bool failed = false;
    try { callable(); }
    catch (const ChartSelectorDurationCompatibilityRequired &) { failed = true; }
    assert(failed);
  };
  expectCompatibility([&] { fixture.session->ResolveChartSelectorQuery(query); });
  resolved.best = best;
  expectCompatibility([&] { fixture.session->SelectChartSelectorPage(resolved, 0, 3); });
  expectCompatibility([&] { fixture.session->SelectChartSelectorPage(query, 0, 3); });
  expectCompatibility([&] { fixture.session->FindChartSelectorIndex(query, "sha256:x"); });
  query.sortId = "TITLE";
  compareWithIndex(fixture, query);
}

void errorsAndCancellation() {
  Fixture fixture;
  fixture.seed(10);
  auto query = fixture.query();
  std::stop_source cancellation;
  cancellation.request_stop();
  expectFailure([&] { fixture.session->ResolveChartSelectorQuery(query, cancellation.get_token()); });
  expectFailure([&] { fixture.session->SelectChartSelectorPage(query, 0, 1, cancellation.get_token()); });
  expectFailure([&] { fixture.session->FindChartSelectorIndex(query, "sha256:x", cancellation.get_token()); });
  fixture.execute("DROP TABLE chart_meta");
  expectFailure([&] { fixture.session->ResolveChartSelectorQuery(query); });
  expectFailure([&] { fixture.session->SelectChartSelectorPage(query, 0, 1); });
  expectFailure([&] { fixture.session->FindChartSelectorIndex(query, "sha256:x"); });
}

void nullableMetadataAndPathIdentity() {
  Fixture fixture;
  fixture.seed(20);
  fixture.execute("UPDATE chart_meta SET sha256=md5,title=NULL,artist=NULL,"
                  "difficulty=NULL,level=NULL,length=NULL,min_bpm=NULL,max_bpm=NULL,"
                  "keys=NULL,total_notes=NULL WHERE md5=printf('%032x',0)");
  fixture.execute("UPDATE chart_meta SET title='',artist='',difficulty=0,"
                  "level=0,length=0,min_bpm=0,max_bpm=0,total_notes=-10 "
                  "WHERE md5=printf('%032x',2)");
  fixture.execute("UPDATE chart_meta SET title='A' || char(0) || 'b', "
                  "artist='A' || char(0) || 'b' WHERE md5=printf('%032x',4)");
  fixture.execute("UPDATE chart_meta SET title='a' || char(0) || 'z', "
                  "artist='a' || char(0) || 'z' WHERE md5=printf('%032x',6)");
  for (const auto sort : {"TITLE", "ARTIST", "LEVEL", "LENGTH", "BPM"}) {
    auto query = fixture.query();
    query.sortId = sort;
    compareWithIndex(fixture, query);
  }
  fixture.execute("UPDATE chart_meta SET sha256='',md5='',title='',"
                  "path=folder || '/extra/../normalized.bms' WHERE md5=printf('%032x',0)");
  compareWithIndex(fixture, fixture.query());
  auto query = fixture.query();
  fixture.session->ResolveChartSelectorQuery(query);
  const auto first = fixture.session->SelectChartSelectorPage(query, 0, 20);
  for (std::size_t index = 0; index < first.size(); ++index) {
    if (first[index].meta.SHA256.empty()) {
      assert(fixture.session->FindChartSelectorIndex(query,
          "path:" + fspath_to_utf8(first[index].meta.BmsPath.lexically_normal())) == index);
    }
  }
}

void boundedPagesAndQueryLifetime() {
  Fixture fixture;
  fixture.seed(10000);
  auto query = fixture.query();
  assert(fixture.session->ResolveChartSelectorQuery(query) == 5000);
  QueryTrace trace;
  fixture.trace(&trace);
  assert(fixture.session->SelectChartSelectorPage(query, 0, 128).size() == 128);
  assert(fixture.session->SelectChartSelectorPage(query, 4992, 128).size() == 8);
  fixture.trace(nullptr);
  assert(trace.richRows == 136);
  assert(trace.sorts == 0);
  assert(trace.vmSteps < 300000);
  for (const auto &sql : trace.statements) {
    if (sql.starts_with("PRAGMA")) continue;
    const auto plan = repository_test::explainPlan(fixture.sessionDatabase, sql);
    assert(repository_test::planContains(plan, "idx_chart_meta_selector_title"));
    assert(repository_test::planContains(plan, "idx_chart_meta_selector_representative"));
    assert(!repository_test::planContains(plan, "USE TEMP B-TREE FOR ORDER BY"));
  }
  QueryTrace randomTrace;
  fixture.trace(&randomTrace);
  const auto randomIndices = fixture.session->RandomChartMetaIndices({}, {}, {});
  fixture.trace(nullptr);
  assert(randomIndices[0] >= 0 && randomIndices[0] < 5000);
  assert(randomIndices[1] >= 0 && randomIndices[1] < 5000 && randomIndices[2] == -1);
  assert(randomTrace.richRows == 0 && randomTrace.maximumColumns <= 5);
  for (const bool scoped : {false, true}) {
    for (const int mode : {0, 5, -5}) {
      ChartMetaQuery filtered;
      if (mode) filtered.keyMode = mode;
      if (scoped) filtered.exactFolder = fixture.root / "songs/nested";
      QueryTrace countTrace;
      fixture.trace(&countTrace);
      const auto start = std::chrono::steady_clock::now();
      fixture.session->CountChartMeta(filtered);
      const auto elapsed = std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now() - start).count();
      fixture.trace(nullptr);
      assert(countTrace.richRows == 0 && countTrace.maximumColumns == 1 && countTrace.sorts == 0);
      std::cout << "Built-in key-mode count, 10000 charts, mode=" << mode
                << " folder=" << scoped << ": " << elapsed << " ms, "
                << countTrace.vmSteps << " VM steps\n";
      if (scoped) {
        for (const auto &sql : countTrace.statements) {
          if (!sql.starts_with("SELECT COUNT(*)")) continue;
          const auto plan = repository_test::explainPlan(fixture.sessionDatabase, sql);
          assert(repository_test::planContains(plan, "idx_chart_meta_folder"));
        }
      }
    }
  }
  auto best = std::make_shared<ScoreBestCache>();
  query.best = best;
  auto noFunctionRemains = [&] {
    SqliteStatementHandle statement;
    assert(prepareSqliteStatement(fixture.sessionDatabase,
        "SELECT selector_score('',0,0,0)", statement) == SQLITE_ERROR);
  };
  for (const auto sort : {"SCORE", "CLEAR", "DURATION", "TITLE"}) {
    query.sortId = sort;
    fixture.session->ResolveChartSelectorQuery(query);
    noFunctionRemains();
    fixture.session->SelectChartSelectorPage(query, 0, 3);
    noFunctionRemains();
    fixture.session->FindChartSelectorIndex(query, "sha256:missing");
    noFunctionRemains();
    for (int operation = 0; operation < 3; ++operation) {
      std::stop_source cancellation;
      trace.cancel = &cancellation;
      fixture.trace(&trace);
      expectFailure([&] {
        if (operation == 0) fixture.session->ResolveChartSelectorQuery(query, cancellation.get_token());
        if (operation == 1) fixture.session->SelectChartSelectorPage(query, 0, 3, cancellation.get_token());
        if (operation == 2) fixture.session->FindChartSelectorIndex(query, "sha256:missing", cancellation.get_token());
      });
      fixture.trace(nullptr);
      noFunctionRemains();
      fixture.session->SelectChartSelectorPage(query, 0, 3);
      noFunctionRemains();
    }
  }
  fixture.execute("UPDATE chart_meta SET folder='" + fixture.sqlRoot() +
                  "/leaf' WHERE md5=printf('%032x',9999)");
  query = {.recursiveFolder = fixture.root / "leaf"};
  QueryTrace narrow;
  fixture.trace(&narrow);
  assert(fixture.session->ResolveChartSelectorQuery(query) == 1);
  assert(fixture.session->SelectChartSelectorPage(query, 0, 128).size() == 1);
  fixture.trace(nullptr);
  assert(narrow.richRows == 1);
  assert(narrow.vmSteps < 20000);
}

void benchmark() {
  Fixture fixture;
  fixture.seed(100000);
  for (int iteration = 0; iteration < 3; ++iteration) {
    fixture.reopen();
    auto query = fixture.query();
    const auto begin = std::chrono::steady_clock::now();
    const auto count = fixture.session->ResolveChartSelectorQuery(query);
    const auto counted = std::chrono::steady_clock::now();
    const auto first = fixture.session->SelectChartSelectorPage(query, 0, 128);
    const auto paged = std::chrono::steady_clock::now();
    const auto wrapped = fixture.session->SelectChartSelectorPage(query, count - 128, 128);
    const auto finished = std::chrono::steady_clock::now();
    assert(count == 50000 && first.size() == 128 && wrapped.size() == 128);
    auto milliseconds = [](auto duration) {
      return std::chrono::duration<double, std::milli>(duration).count();
    };
    std::cout << "SQLite 100k connection-cold/os-warm iteration=" << iteration
              << " count_ms=" << milliseconds(counted - begin)
              << " first128_ms=" << milliseconds(paged - counted)
              << " wrapped128_ms=" << milliseconds(finished - paged)
              << " first_view_ms=" << milliseconds(finished - begin) << '\n';
  }
  QueryTrace trace;
  fixture.trace(&trace);
  auto query = fixture.query();
  fixture.session->ResolveChartSelectorQuery(query);
  fixture.session->SelectChartSelectorPage(query, 0, 128);
  fixture.trace(nullptr);
  assert(trace.richRows == 128);
  for (const auto &sql : trace.statements) {
    for (const auto &detail : repository_test::explainPlan(fixture.sessionDatabase, sql)) {
      std::cout << "PLAN " << detail << '\n';
    }
  }
  std::cout << "SQL sorts=" << trace.sorts << " rich_rows=" << trace.richRows << '\n';
  fixture.execute("UPDATE chart_meta SET folder='" + fixture.sqlRoot() +
                  "/leaf' WHERE md5>=printf('%032x',99900)");
  query = {.recursiveFolder = fixture.root / "leaf"};
  const auto begin = std::chrono::steady_clock::now();
  assert(fixture.session->ResolveChartSelectorQuery(query) == 50);
  const auto counted = std::chrono::steady_clock::now();
  assert(fixture.session->SelectChartSelectorPage(query, 0, 128).size() == 50);
  const auto paged = std::chrono::steady_clock::now();
  std::cout << "SQLite 100k narrow-100-rows-50-SHA-folder count_ms="
            << std::chrono::duration<double, std::milli>(counted - begin).count()
            << " first128_ms="
            << std::chrono::duration<double, std::milli>(paged - counted).count() << '\n';
}

// Compare the real selector queries on identical data. Reopening only cools
// SQLite's connection cache; fixture creation has already warmed the OS cache.
void benchmarkMmap() {
  for (const int rows : {5000, 100000}) {
    Fixture fixture;
    fixture.seed(rows);
    fixture.execute("UPDATE chart_meta SET subtitle='',sub_artist='',genre=''");
    fixture.execute("PRAGMA wal_checkpoint(TRUNCATE)");
    std::cout << "MMAP_DATABASE rows=" << rows << " bytes="
              << std::filesystem::file_size(fixture.root / "charts.db") << '\n';
    for (const bool keyword : {false, true}) {
      std::optional<std::vector<std::string>> expected;
      for (int iteration = 0; iteration < 8; ++iteration) {
        // Alternate order to avoid consistently favoring the second mode.
        for (int trial = 0; trial < 2; ++trial) {
          const int limit = (iteration + trial) % 2 ? 268435456 : 0;
          fixture.reopen();
          const auto error = executeSqlite(fixture.sessionDatabase,
              ("PRAGMA main.mmap_size=" + std::to_string(limit)).c_str());
          if (error) throw std::runtime_error(*error);
          {
            SqliteStatementHandle setting;
            assert(prepareSqliteStatement(fixture.sessionDatabase,
                "PRAGMA main.mmap_size", setting) == SQLITE_OK);
            if (sqlite3_step(setting.get()) != SQLITE_ROW ||
                sqlite3_column_int64(setting.get(), 0) != limit) {
              throw std::runtime_error("Requested mmap size is unavailable");
            }
          }
          for (int pass = 0; pass < 2; ++pass) {
            auto query = keyword ? ChartSelectorQuery{.keyword = "artist3"}
                                 : fixture.query();
            const auto begin = std::chrono::steady_clock::now();
            const auto count = fixture.session->ResolveChartSelectorQuery(query);
            const auto counted = std::chrono::steady_clock::now();
            assert(count >= 128);
            const auto first = fixture.session->SelectChartSelectorPage(query, 0, 128);
            const auto paged = std::chrono::steady_clock::now();
            const auto middle = fixture.session->SelectChartSelectorPage(query, count / 2, 128);
            const auto last = fixture.session->SelectChartSelectorPage(query, count - 128, 128);
            const auto finished = std::chrono::steady_clock::now();
            std::vector<std::string> identities{std::to_string(count)};
            for (const auto *page : {&first, &middle, &last}) {
              assert(page->size() == 128);
              for (const auto &record : *page) {
                identities.push_back(fspath_to_utf8(record.meta.BmsPath));
                identities.push_back(record.meta.SHA256);
                identities.push_back(record.meta.Title);
              }
            }
            if (!expected) expected = identities;
            assert(identities == *expected);
            int cacheBytes = 0, unused = 0;
            assert(sqlite3_db_status(fixture.sessionDatabase,
                SQLITE_DBSTATUS_CACHE_USED, &cacheBytes, &unused, 0) == SQLITE_OK);
            const auto milliseconds = [](auto duration) {
              return std::chrono::duration<double, std::milli>(duration).count();
            };
            std::cout << "MMAP rows=" << rows
                      << " query=" << (keyword ? "keyword" : "folder")
                      << " iteration=" << iteration << " limit=" << limit
                      << " cache=" << (pass ? "warm" : "connection-cold")
                      << " count_ms=" << milliseconds(counted - begin)
                      << " first128_ms=" << milliseconds(paged - counted)
                      << " total_ms=" << milliseconds(finished - begin)
                      << " sqlite_cache_bytes=" << cacheBytes << '\n';
          }
        }
      }
    }
  }
}

void keywordQueriesAndRawExistence() {
  Fixture fixture;
  fixture.seed(180);
  fixture.execute("UPDATE chart_meta SET subtitle='',sub_artist='',genre='';"
      "UPDATE chart_meta SET genre='needle' WHERE rowid%2=0;"
      "UPDATE chart_meta SET genre=NULL WHERE rowid%7=0;"
      "UPDATE chart_meta SET folder=NULL WHERE rowid%3=0;"
      "INSERT INTO review(sha256,favorite) SELECT DISTINCT sha256,4 "
      "FROM chart_meta WHERE rowid%5=0");
  auto best = std::make_shared<ScoreBestCache>();
  auto clears = std::make_shared<ScoreClearRankCache>();
  std::vector<ChartMetaRecord> raw;
  fixture.session->QueryChartMeta({.keyword = "needle"}, raw);
  for (std::size_t position = 0; position < raw.size(); ++position) {
    best->scoreBySha256[raw[position].meta.SHA256].snapshots[0] = {
        .score = static_cast<int>(position), .maxScore = 200,
        .averageJudgeMicros = static_cast<int>(position * 3)};
    clears->rankBySha256[raw[position].meta.SHA256].ranks[0] = position % 9;
  }
  for (const auto keyword : {"needle", "a", "%", "_", "NEEDLE", "'", "a%0", " ", "absent"}) {
    raw.clear();
    fixture.session->QueryChartMeta({.keyword = keyword}, raw);
    QueryTrace probe;
    fixture.trace(&probe);
    assert(fixture.session->HasChartMetaMatchingKeyword(keyword) == !raw.empty());
    fixture.trace(nullptr);
    assert(probe.statements.size() == 1 && probe.rows <= 1 && probe.richRows == 0);
    assert(probe.maximumColumns <= 1);
    for (const auto sort : {"TITLE", "ARTIST", "BPM", "LENGTH", "LEVEL", "CLEAR",
                            "SCORE", "MISSCOUNT", "DURATION", "LASTUPDATE",
                            "RIVALCOMPARE_CLEAR", "RIVALCOMPARE_SCORE", "unknown"}) {
      ChartSelectorQuery query{.keyword = keyword, .sortId = sort,
                               .best = best, .clears = clears};
      compareWithIndex(fixture, query);
    }
  }
  for (const auto mode : {"ALL", "7KEY", "14KEY", "9KEY", "5KEY", "10KEY",
                          "24KEY", "48KEY", "SINGLE", "DOUBLE", "invalid"}) {
    for (const auto difficulty : {"ALL", "BEGINNER", "NORMAL", "HYPER", "ANOTHER",
                                  "INSANE", "SCRATCH CHART", "LONG NOTE CHART",
                                  "SPEED CHANGE CHART", "invalid"}) {
      compareWithIndex(fixture, {.keyword = "needle", .modeFilter = mode,
                                 .difficultyFilter = difficulty});
    }
  }
  fixture.execute("INSERT OR REPLACE INTO review(sha256,favorite) "
                  "SELECT DISTINCT sha256,8 FROM chart_meta");
  assert(fixture.session->HasChartMetaMatchingKeyword("needle"));
  compareWithIndex(fixture, {.keyword = "needle", .modeFilter = "48KEY",
                             .difficultyFilter = "INSANE"});
  fixture.execute("UPDATE chart_meta SET genre=NULL");
  assert(!fixture.session->HasChartMetaMatchingKeyword("%"));
  compareWithIndex(fixture, {.keyword = "%"});
}

void recentScoreCommandsBatchHashLookups() {
  Fixture fixture;
  fixture.seed(4); // Two installations each of hashes 0 and 1.
  fixture.execute("INSERT INTO chart_meta(path,md5,sha256,title) VALUES "
                  "('@androidtree@/tree/Charts/song.bms','',printf('%064x',10),'Z'),"
                  "('@androidarchive@/id/songs.zip/song.bms','',printf('%064x',10),'A'),"
                  "('','',printf('%064x',10),'No path'),"
                  "('invalid.bms','','invalid','Invalid hash')");
  RecentScoreImprovements improvements;
  auto &hashes = improvements.score[2];
  for (int i = 0; i < 256; ++i) {
    const auto digits = std::to_string(i);
    hashes.insert(std::string(64 - digits.size(), '0') + digits);
  }
  hashes.insert(" " + std::string(63, '0') + "A ");
  hashes.insert("invalid");
  const auto load = [&](std::stop_token stop = {}) {
    return MusicSelectRepositoryProjection::loadDirectoryRecords(
        *fixture.session, {.id = {"command:score-update:2"},
                           .kind = skin::MusicSelectBarKind::Command},
        1, &improvements, stop);
  };

  std::stop_source cancellation;
  QueryTrace interrupted{.cancel = &cancellation};
  fixture.trace(&interrupted);
  expectFailure([&] { (void)load(cancellation.get_token()); });
  QueryTrace trace;
  fixture.trace(&trace);
  const auto records = load();
  fixture.trace(nullptr);
  assert(trace.statements.size() == 2 && trace.richRows <= 7);
  assert(records.size() == 6);
  const auto path = [](const auto &record) { return record.meta.BmsPath; };
  assert(std::ranges::is_sorted(records, {}, path));
  for (const auto &expected : {"@androidtree@/tree/Charts/song.bms",
                               "@androidarchive@/id/songs.zip/song.bms"}) {
    assert(std::ranges::count(records, std::filesystem::path(expected), path) == 1);
  }

  // All 257 inputs refer to the same song, regardless of iteration order.
  hashes.clear();
  for (int i = 0; i <= 256; ++i) {
    hashes.insert(std::string(i, ' ') + std::string(63, '0') + "a");
  }
  assert(load().size() == 2);
}

void keywordSnapshotCancellationAndChangedRestriction() {
  Fixture fixture;
  fixture.seed(1000);
  fixture.execute("UPDATE chart_meta SET subtitle='',sub_artist='',genre='needle'");
  ChartSelectorQuery query{.keyword = "needle"};
  assert(fixture.session->ResolveChartSelectorQuery(query) == 500);
  auto changed = query;
  changed.keyword = "absent";
  assert(fixture.session->SelectChartSelectorPage(changed, 490, 128).empty());
  assert(!fixture.session->FindChartSelectorIndex(changed, "sha256:" + std::string(64, '0')));
  fixture.execute("UPDATE chart_meta SET genre='absent' WHERE rowid<=2");
  expectFailure([&] { fixture.session->SelectChartSelectorPage(query, 128, 128); });
  expectFailure([&] { fixture.session->FindChartSelectorIndex(query, "sha256:missing"); });
  assert(fixture.session->ResolveChartSelectorQuery(query) == 499);
  fixture.reopen();
  expectFailure([&] { fixture.session->SelectChartSelectorPage(query, 128, 128); });
  assert(fixture.session->ResolveChartSelectorQuery(query) == 499);
  for (int operation = 0; operation < 4; ++operation) {
    std::stop_source cancellation;
    QueryTrace trace;
    trace.cancel = &cancellation;
    fixture.trace(&trace);
    expectFailure([&] {
      if (operation == 0) fixture.session->HasChartMetaMatchingKeyword("needle", cancellation.get_token());
      if (operation == 1) fixture.session->ResolveChartSelectorQuery(query, cancellation.get_token());
      if (operation == 2) fixture.session->SelectChartSelectorPage(query, 128, 128, cancellation.get_token());
      if (operation == 3) fixture.session->FindChartSelectorIndex(query, "sha256:missing", cancellation.get_token());
    });
    fixture.trace(nullptr);
    assert(fixture.session->HasChartMetaMatchingKeyword("needle"));
    assert(fixture.session->SelectChartSelectorPage(query, 128, 128).size() == 128);
  }
  assert(fixture.session->SetSongReviewFavorite(std::string(63, '0') + "1", 4));
  expectFailure([&] { fixture.session->SelectChartSelectorPage(query, 128, 128); });
  expectFailure([&] { fixture.session->FindChartSelectorIndex(query, "sha256:missing"); });
  assert(fixture.session->ResolveChartSelectorQuery(query) == 498);
  assert(fixture.session->SelectChartSelectorPage(query, 128, 128).size() == 128);
}

}

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--benchmark-mmap") {
    benchmarkMmap();
    return 0;
  }
  scoreFilteredRandomQueries();
  builtInKeyModeQueries();
  missingChartSelectionAcrossIndexing();
  builtInRandomQueries();
  differentialQueries();
  durationOverflowCompatibility();
  errorsAndCancellation();
  nullableMetadataAndPathIdentity();
  boundedPagesAndQueryLifetime();
  keywordQueriesAndRawExistence();
  recentScoreCommandsBatchHashLookups();
  keywordSnapshotCancellationAndChangedRestriction();
  if (argc > 1) benchmark();
  std::cout << "chart_selector_query_tests passed\n";
}
