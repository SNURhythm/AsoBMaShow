#include "music_select/MusicSelectPropertyProjection.h"

#include "music_select_runtime_ledger_assertions.h"

#include "AssistOptionUtils.h"
#include "scene/play/SkinGameplayGraphState.h"

#include <cmath>
#include <iostream>
#include <string_view>

namespace {

int failures = 0;

void require(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

const MusicSelectBar &selectedSong(MusicSelectBarManagerSnapshot &bars) {
  MusicSelectBar song;
  song.id = {"sha256:abc"};
  song.kind = skin::MusicSelectBarKind::Song;
  song.title = "Title Subtitle";
  song.selectable = true;
  song.presentation = {.kind = skin::MusicSelectBarKind::Song,
                       .title = song.title,
                       .exists = true,
                       .lamp = 7,
                       .difficulty = 4,
                       .level = 12};
  song.chart.emplace();
  song.chart->hasDocument = true;
  song.chart->hasBga = true;
  song.chart->hasRandomSequence = true;
  song.chart->songReviewFavorite = 0x5;
  song.chart->meta.Title = "Title";
  song.chart->meta.SubTitle = "Subtitle";
  song.chart->meta.Genre = "Genre";
  song.chart->meta.Artist = "Artist";
  song.chart->meta.SubArtist = "Sub Artist";
  song.chart->meta.MD5 = "md5";
  song.chart->meta.SHA256 = "abc";
  song.chart->meta.PlayLevel = 12;
  song.chart->meta.TotalNotes = 500;
  song.chart->meta.Total = 276.5;
  song.chart->meta.TotalLongNotes = 25;
  song.chart->meta.TotalScratchNotes = 40;
  song.chart->meta.TotalBackSpinNotes = 5;
  song.chart->meta.TotalLandmineNotes = 2;
  song.chart->meta.MinBpm = 120;
  song.chart->meta.MaxBpm = 180;
  song.chart->meta.MostPrevalentBpm = 150;
  song.chart->meta.PlayLength = 154'000'000;
  song.chart->meta.Difficulty = 4;
  song.chart->meta.Rank = 2;
  song.chart->meta.KeyMode = 7;
  song.chart->meta.LnMode = 2;
  song.score = ScoreBestSnapshot{.score = 800,
                                 .maxScore = 1000,
                                 .judgementCounts = {250, 100, 50, 25, 10},
                                 .fast = 17,
                                 .slow = 19,
                                 .playCount = 9,
                                 .clearCount = 7,
                                 .lastPlayedUnixSeconds = 1'700'000'000,
                                 .maxCombo = 321,
                                 .comboBreak = 12,
                                 .badPoints = 8,
                                 .clearType = kClearTypeExHardClearRank};
  song.rivalScore = ScoreBestSnapshot{.score = 750,
                                      .maxScore = 1000,
                                      .judgementCounts = {200, 100, 75, 40, 20},
                                      .maxCombo = 300,
                                      .comboBreak = 20,
                                      .clearType = kClearTypeHardClearRank};
  song.replayExists = {true, false, true, false};
  bars.rows.push_back(std::move(song));
  bars.directoryText = "Root > Folder > ";
  return bars.rows.front();
}

void testSelectedScorePercentageProperties() {
  MusicSelectBarManagerSnapshot bars;
  (void)selectedSong(bars);
  auto &song = bars.rows.front();
  song.score->score = 813;
  const auto values = projectMusicSelectProperties(AppSettings{}, bars, {});
  const int expectedPercent[] = {50, 20, 10, 5, 2};
  const double expectedRates[] = {0.5, 0.2, 0.1, 0.05, 0.02};
  for (int index = 0; index < 5; ++index) {
    const int id = 85 + index;
    require(values.integers.contains(id) &&
                values.integers.at(id) == expectedPercent[index],
            "selected judgment percentages use the persisted score note count");
    require(values.floats.contains(id) &&
                std::abs(values.floats.at(id) - expectedRates[index]) < 0.000001,
            "selected judgment float percentages are available to Lua properties");
  }
  for (const int id : {115, 155}) {
    require(values.integers.contains(id) && values.integers.at(id) == 81 &&
                values.integers.contains(id + 1) &&
                values.integers.at(id + 1) == 30,
            "total-score aliases expose both integer and fractional percent");
  }
  song.score->maxScore = 0;
  const auto zero = projectMusicSelectProperties(AppSettings{}, bars, {});
  for (int id = 85; id <= 89; ++id) {
    require(!zero.integers.contains(id) && !zero.floats.contains(id),
            "zero-note score judgment percentages retain unavailable sentinels");
  }
  require(zero.integers.contains(115) && zero.integers.at(115) == 100 &&
              zero.integers.contains(116) && zero.integers.at(116) == 0,
          "zero-note total score preserves ScoreDataProperty's full-rate default");
  song.score.reset();
  const auto missing = projectMusicSelectProperties(AppSettings{}, bars, {});
  for (const int id : {85, 86, 87, 88, 89, 115, 116, 155, 156}) {
    require(!missing.integers.contains(id),
            "missing selected scores keep percentage numbers unavailable");
  }
}

void testCourseGraphRatesUseCourseNotes() {
  MusicSelectBar course;
  course.kind = skin::MusicSelectBarKind::Grade;
  course.courseTotalNotes = 1'000;
  course.score = ScoreBestSnapshot{.score = 1'450,
                                   .maxScore = 2'000,
                                   .judgementCounts = {500, 250, 100, 50, 25},
                                   .maxCombo = 612};
  MusicSelectBarManagerSnapshot bars;
  bars.rows.push_back(std::move(course));
  const auto values = projectMusicSelectProperties(AppSettings{}, bars, {});
  const double expected[] = {0.5, 0.25, 0.1, 0.05, 0.025, 0.612};
  for (int index = 0; index < 6; ++index) {
    const int id = 140 + index;
    require(values.rates.contains(id) &&
                std::abs(values.rates.at(id) - expected[index]) < 0.000001,
            "course bars expose judgment and combo graph rates without a song chart");
  }
  require(values.rates.contains(147) &&
              std::abs(values.rates.at(147) - 1.45) < 0.000001,
          "course EX graph rate divides by notes without the song-only factor two");
  bars.rows.front().courseTotalNotes = 0;
  bars.rows.front().score->judgementCounts[1] = 0;
  const auto zero = projectMusicSelectProperties(AppSettings{}, bars, {});
  require(zero.rates.contains(140) && std::isinf(zero.rates.at(140)) &&
              zero.rates.contains(141) && std::isnan(zero.rates.at(141)) &&
              zero.rates.contains(147) && std::isinf(zero.rates.at(147)),
          "scored zero-note courses retain Java floating-point division results");
  bars.rows.front().score.reset();
  const auto missing = projectMusicSelectProperties(AppSettings{}, bars, {});
  for (const int id : {140, 141, 142, 143, 144, 145, 147}) {
    require(missing.rates.contains(id) && missing.rates.at(id) == 0.0,
            "unplayed course graph rates are zero");
  }
}

void testProjectsEffectiveBackgroundWithoutChangingPreferences() {
  AppSettings settings;
  settings.bgaEnabled = false;
  settings.bgaDisplayMode = AppSettings::BgaDisplayMode::Stretch;
  MusicSelectBarManagerSnapshot bars;
  const auto old = projectMusicSelectProperties(settings, bars, {});
  require(old.imageIndexes.at(72) == 2 && old.imageIndexes.at(73) == 0 &&
              settings.skinBgaMode == 0 && settings.skinBgaExpandMode == 1,
          "inconsistent old selectors project actual playback without rewriting preferences");
  settings.bgaEnabled = true;
  settings.skinBgaMode = 1;
  settings.bgaDisplayMode = AppSettings::BgaDisplayMode::Fill;
  const auto automatic = projectMusicSelectProperties(settings, bars, {});
  require(automatic.imageIndexes.at(72) == 1 && automatic.imageIndexes.at(73) == 1,
          "AUTO and Fill survive the background projection");
}

void testProjectsSelectedSongAndPlayerConfiguration() {
  AppSettings settings;
  settings.skinModeFilterName = "14KEY";
  settings.skinDifficultyFilterName = "ANOTHER";
  settings.skinSortId = "SCORE";
  settings.skinTargetId = "RATE_AA";
  settings.skinTargetList = {"RATE_A-", "RATE_A", "RATE_A+", "RATE_AA-",
                             "RATE_AA", "RATE_AA+", "MAX"};
  settings.skinChartReplicationMode = "RIVALOPTION";
  settings.selectedGaugeType = "hard";
  settings.selectedGaugeAutoShiftMode = "best_clear";
  settings.selectedGaugeAutoShiftLowerBound = "easy";
  settings.selectedPlayOption = "R-RANDOM";
  settings.skinPlayer2RandomOption = 9;
  settings.skinDoublePlayOption = 3;
  settings.skinBgaMode = 2;
  settings.skinBgaExpandMode = 1;
  settings.selectedLnMode = "CN";
  settings.selectedAssistOption = assist_options::kBpmGuide;
  settings.visibleTimeDurationMilliseconds = 600;
  settings.gameplayHispeed = 2.75F;
  settings.hispeedFixMode = AppSettings::HiSpeedFixMode::Max;
  settings.customJudge = true;
  settings.showJudgeArea = true;
  settings.markProcessedNotes = true;
  settings.notesDisplayTimingAutoAdjust = true;
  settings.notesDisplayTimingMilliseconds = -8;
  settings.autoSaveReplay = {1, 2, 3, 4};
  settings.guideSoundEffects = true;
  settings.extraNoteDepth = 3;
  settings.mineMode = 1;
  settings.scrollMode = 2;
  settings.longNoteModifierMode = 4;
  settings.sevenToNinePattern = 5;
  settings.sevenToNineType = 6;
  settings.constantScroll = true;
  settings.bgaEnabled = false;
  settings.presentation().laneCoverEnabled = true;
  settings.presentation().liftEnabled = true;
  settings.presentation().hiddenEnabled = false;
  settings.hispeedAutoAdjust = true;
  settings.notePriorityMode = AppSettings::NotePriorityMode::Duration;
  settings.audioVideo.audio.masterVolume = 0.75F;
  settings.audioVideo.audio.keysoundVolume = 0.5F;
  settings.audioVideo.audio.bgmVolume = 0.25F;

  MusicSelectBarManagerSnapshot bars;
  (void)selectedSong(bars);
  MusicSelectPropertyRuntimeSnapshot runtime;
  runtime.wallClock = {.year = 2026,
                       .month = 9,
                       .day = 2,
                       .hour = 17,
                       .minute = 4,
                       .second = 5};
  runtime.applicationUptimeMillis = 3'723'000;
  runtime.framesPerSecond = 144;
  runtime.panelState = 2;
  runtime.selectedReplay = 2;
  runtime.sortIndex = 6;
  runtime.playerName = "Player";
  runtime.rivalName = "Rival";
  runtime.searchWord = "needle";
  runtime.tableName = "Table";
  runtime.tableLevel = "★12";
  runtime.tableFullName = "Table ★12";
  runtime.irName = "IR";
  runtime.irUserName = "IR Player";
  runtime.irOnline = true;
  runtime.updateScore = false;
  runtime.stageFileAvailable = true;
  runtime.backBmpAvailable = false;
  runtime.bannerAvailable = true;
  runtime.playerHistory = {.playCount = 9,
                           .clearCount = 7,
                           .judgementCounts = {11, 12, 13, 14, 15},
                           .playDurationSeconds = 7'323};

  const auto values =
      projectMusicSelectProperties(settings, bars, runtime);

  require(values.strings.at(1) == "Rival" &&
              values.strings.at(2) == "Player" &&
              values.strings.at(3) == "RANK AA" &&
              values.strings.at(200) == "RANK A" &&
              values.strings.at(209) == "RANK AA-" &&
              values.strings.at(210) == "RANK AA+" &&
              values.strings.at(219) == "RANK A-" &&
              values.strings.at(10) == "Title" &&
              values.strings.at(12) == "Title Subtitle" &&
              values.strings.at(16) == "Artist Sub Artist" &&
              values.strings.at(1000) == "Root > Folder > " &&
              values.strings.at(1010) == "beatoraja 0.8.9",
          "StringPropertyFactory values follow the selected SongData, "
          "selector, and target-list ring");
  require(values.booleans.at(2) && !values.booleans.at(1) &&
              values.booleans.at(5) && values.booleans.at(1102) &&
              values.booleans.at(197) && !values.booleans.at(1197) &&
              values.booleans.at(1200) && values.booleans.at(1207) &&
              values.booleans.at(22) && values.booleans.at(179) &&
              !values.booleans.at(170) && values.booleans.at(171) &&
              !values.booleans.at(190) && values.booleans.at(191) &&
              !values.booleans.at(192) && values.booleans.at(193) &&
              values.booleans.at(194) && !values.booleans.at(195) &&
              values.booleans.at(625) &&
              !values.booleans.at(200) && values.booleans.at(201) &&
              !values.booleans.at(202) && !values.booleans.at(203) &&
              !values.booleans.at(204) && !values.booleans.at(205) &&
              !values.booleans.at(206) && !values.booleans.at(207) &&
              values.booleans.at(352) && !values.booleans.at(353) &&
              !values.booleans.at(354) &&
              values.booleans.at(60) && !values.booleans.at(61),
          "BooleanPropertyFactory selector, clear, replay, panel, rival, and save flags are exact");
  require(values.integers.at(20) == 144 &&
              values.integers.at(21) == 2026 &&
              values.integers.at(22) == 9 &&
              values.integers.at(27) == 1 &&
              values.integers.at(28) == 2 &&
              values.integers.at(29) == 3 &&
              values.integers.at(30) == 9 &&
              values.integers.at(31) == 7 &&
              values.integers.at(32) == 2 &&
              values.integers.at(333) == 50,
          "ValueType clock and PlayerData values use source integer arithmetic");
  require(values.integers.contains(100) && values.integers.at(100) == 129100 &&
              values.integers.at(71) == 800 &&
              values.integers.at(72) == 1000 &&
              values.integers.at(74) == 500 &&
              values.integers.at(75) == 321 &&
              values.integers.at(76) == 8 &&
              values.integers.at(77) == 9 &&
              values.integers.at(78) == 7 &&
              values.integers.at(79) == 2 &&
              values.integers.at(80) == 250 &&
              values.integers.at(84) == 10 &&
              values.integers.at(110) == 250 &&
              values.integers.at(114) == 10 &&
              !values.integers.contains(350) &&
              !values.integers.contains(351) &&
              !values.integers.contains(352) &&
              !values.integers.contains(353) &&
              values.integers.at(423) == 17 &&
              values.integers.at(424) == 19 &&
              values.integers.at(280) == 200 &&
              values.integers.at(284) == 20 &&
              values.integers.at(400) == 2 &&
              !values.integers.contains(368) &&
              values.integers.at(425) == 35 &&
              values.integers.at(90) == 180 &&
              values.integers.at(91) == 120 &&
              !values.integers.contains(92) &&
              values.integers.at(96) == 12 &&
              values.integers.at(102) == 80 &&
              values.integers.at(103) == 0 &&
              values.integers.contains(154) && values.integers.at(154) == 89 &&
              values.integers.at(121) == 750 &&
              values.integers.at(271) == 750 &&
              values.integers.at(1163) == 2 &&
              values.integers.at(1164) == 34,
          "selected score, score point, chart, rival, rate, BPM, and length "
          "integers match ValueType");
  require(values.imageIndexes.at(10) == 4 &&
              values.imageIndexes.at(11) == 4 &&
              values.imageIndexes.at(12) == 6 &&
              values.imageIndexes.at(40) == 3 &&
              values.imageIndexes.at(42) == 3 &&
              values.imageIndexes.at(43) == 9 &&
              values.imageIndexes.at(54) == 3 &&
              values.imageIndexes.at(55) == 2 &&
              values.imageIndexes.at(72) == 2 &&
              values.imageIndexes.at(73) == 1 &&
              values.imageIndexes.at(78) == 3 &&
              values.imageIndexes.at(301) == 1 &&
              values.imageIndexes.contains(302) &&
              values.imageIndexes.at(302) == 0 &&
              values.imageIndexes.at(306) == 1 &&
              values.imageIndexes.contains(304) &&
              values.imageIndexes.at(304) == 0 &&
              values.imageIndexes.contains(307) &&
              values.imageIndexes.at(307) == 1 &&
              values.imageIndexes.at(308) == 1 &&
              values.imageIndexes.at(340) == 1 &&
              values.imageIndexes.at(400) == 1,
          "IndexType uses pinned filter, option, gauge, and PlayConfig numbering");
  require(values.rates.at(1) == 0.0 &&
              values.rates.at(103) == 1.2 &&
              values.rates.at(105) == 0.0 &&
              values.rates.at(108) == 1.2 &&
              values.rates.at(110) == 0.8 &&
              values.rates.at(113) == 0.0 &&
              values.rates.at(115) == 0.75 &&
              values.rates.at(140) == 0.5 &&
              values.rates.at(141) == 0.2 &&
              values.rates.at(142) == 0.1 &&
              values.rates.at(143) == 0.05 &&
              values.rates.at(144) == 0.02 &&
              values.rates.at(145) == 0.642 &&
              values.rates.at(147) == 0.8 &&
              values.floats.at(310) == 2.75 &&
              values.rates.at(17) == 0.75 &&
              values.rates.at(18) == 0.5 &&
              values.rates.at(19) == 0.25,
          "FloatPropertyFactory rates retain their source domains");
}

void testSelectedSongClearIsIndependentOfBestExAttempt() {
  AppSettings settings;
  MusicSelectBarManagerSnapshot bars;
  selectedSong(bars);
  auto &song = bars.rows.front();
  song.score->clearType = kClearTypeFailedRank;
  constexpr std::array<int, 11> clearIds{
      100, 101, 1100, 1101, 102, 103, 104, 1102, 105, 1103, 1104};
  for (int lamp = 1; lamp <= 8; ++lamp) {
    song.presentation.lamp = lamp;
    const auto values = projectMusicSelectProperties(settings, bars, {});
    require(values.imageIndexes.at(370) == lamp,
            "selected Song clear image uses independent best-clear lamp IDs");
    for (std::size_t index = 0; index < clearIds.size(); ++index) {
      require(values.booleans.at(clearIds[index]) ==
                  (static_cast<int>(index) == lamp),
              "all selected Song clear conditions use independent best clear");
    }
    require(values.integers.at(71) == 800 &&
                values.integers.at(80) == 250 &&
                values.integers.at(75) == 321 &&
                song.score->clearType == kClearTypeFailedRank,
            "lower-EX clear evidence does not replace best-EX attempt fields");
  }
  song.kind = skin::MusicSelectBarKind::Grade;
  song.presentation.kind = skin::MusicSelectBarKind::Grade;
  song.presentation.lamp = 8;
  song.score->clearType = kClearTypeHardClearRank;
  const auto grade = projectMusicSelectProperties(settings, bars, {});
  require(grade.imageIndexes.at(370) == 6,
          "Grade clear converts the normal-option native HARD rank to ID 6");
  for (std::size_t index = 0; index < clearIds.size(); ++index) {
    require(grade.booleans.at(clearIds[index]) == (index == 6),
            "all Grade clear conditions retain normal-option score semantics");
  }
}

void testProjectsCourseContract() {
  AppSettings settings;
  MusicSelectBar course;
  course.kind = skin::MusicSelectBarKind::Grade;
  course.title = "Course";
  course.presentation = {.kind = skin::MusicSelectBarKind::Grade,
                         .exists = true,
                         .lamp = 6};
  course.score = ScoreBestSnapshot{.score = 1'450,
                                   .maxScore = 2'000,
                                   .playCount = 4,
                                   .clearCount = 3,
                                   .maxCombo = 612,
                                   .badPoints = 40,
                                   .clearType = kNoClearTypeRank};
  course.courseStages = {
      {.title = "One", .hasPath = true},
      {.title = std::nullopt, .hasPath = false},
  };
  course.courseConstraints = {
      skin::MusicSelectCourseConstraint::Class,
      skin::MusicSelectCourseConstraint::NoGood,
      skin::MusicSelectCourseConstraint::Gauge7Keys,
      skin::MusicSelectCourseConstraint::Hcn,
  };
  MusicSelectBarManagerSnapshot bars;
  bars.rows.push_back(std::move(course));
  const auto values = projectMusicSelectProperties(
      settings, bars, MusicSelectPropertyRuntimeSnapshot{});
  require(values.strings.at(150) == "One" &&
              values.strings.at(151) == "(no song) ----",
          "GradeBar course titles preserve missing-song source text");
  require(values.booleans.at(1002) && values.booleans.at(1006) &&
              values.booleans.at(1012) && values.booleans.at(1017) &&
              !values.booleans.at(1003) && !values.booleans.at(1015),
          "GradeBar constraints project the exact CourseData enum options");
  require(values.booleans.at(100),
          "GradeBar not-played reads only the pinned normal-option score even when another option supplies its lamp");
  require(values.imageIndexes.at(370) == 0 &&
              !values.booleans.at(104),
          "GradeBar selected clear properties use the normal score instead of its aggregate lamp");
  require(values.integers.at(71) == 1'450 &&
              values.integers.at(72) == 2'000 &&
              values.integers.at(75) == 612 &&
              values.integers.at(76) == 40 &&
              values.integers.at(77) == 4 &&
              values.integers.at(78) == 3 &&
              values.integers.at(102) == 72 &&
              values.rates.at(110) == 0.725,
          "GradeBar projects SelectableBar score values without SongData");
}

void testUnavailableSongRatesStayZeroWithoutNotes() {
  AppSettings settings;
  MusicSelectBar song;
  song.kind = skin::MusicSelectBarKind::Song;
  song.presentation = {.kind = skin::MusicSelectBarKind::Song,
                       .exists = false};
  song.chart.emplace();
  song.chart->meta.TotalNotes = 0;
  song.score = ScoreBestSnapshot{.score = 10,
                                 .maxScore = 20,
                                 .judgementCounts = {1, 2, 3, 4, 5},
                                 .maxCombo = 6,
                                 .comboBreak = 7};
  MusicSelectBarManagerSnapshot bars;
  bars.rows.push_back(std::move(song));

  const auto values = projectMusicSelectProperties(
      settings, bars, MusicSelectPropertyRuntimeSnapshot{});
  for (int id = 140; id <= 145; ++id) {
    require(std::isfinite(values.rates.at(id)) && values.rates.at(id) == 0.0,
            "zero-note judgement and combo rates remain source-default zero");
  }
  require(std::isfinite(values.rates.at(147)) &&
              values.rates.at(147) == 0.0 &&
              values.integers.at(76) == 0 &&
              values.integers.at(177) == 0,
          "zero-note score rate and unavailable BP remain zero");
}

void testProjectsExactBarClassConditions() {
  AppSettings settings;
  MusicSelectPropertyRuntimeSnapshot runtime;
  constexpr std::array directoryKinds{
      skin::MusicSelectBarKind::Folder,
      skin::MusicSelectBarKind::Table,
      skin::MusicSelectBarKind::Hash,
      skin::MusicSelectBarKind::Command,
      skin::MusicSelectBarKind::Container,
      skin::MusicSelectBarKind::SearchWord,
      skin::MusicSelectBarKind::SameFolder,
  };
  for (const auto kind : directoryKinds) {
    MusicSelectBarManagerSnapshot bars;
    bars.rows.push_back({.kind = kind,
                         .presentation = {.kind = kind, .exists = true},
                         .selectable = true});
    const auto values = projectMusicSelectProperties(settings, bars, runtime);
    require(values.booleans.at(1) && !values.booleans.at(5),
            "every and only DirectoryBar subtype is a non-playable folder bar");
  }

  for (const auto kind : {skin::MusicSelectBarKind::Grade,
                          skin::MusicSelectBarKind::RandomCourse,
                          skin::MusicSelectBarKind::Executable}) {
    MusicSelectBarManagerSnapshot bars;
    bars.rows.push_back({.kind = kind,
                         .presentation = {.kind = kind, .exists = true}});
    const auto values = projectMusicSelectProperties(settings, bars, runtime);
    require(!values.booleans.at(1) && values.booleans.at(5),
            "playable course and executable bar classes follow Beatoraja");
  }

  MusicSelectBarManagerSnapshot unplayed;
  MusicSelectBar song;
  song.kind = skin::MusicSelectBarKind::Song;
  song.presentation = {.kind = skin::MusicSelectBarKind::Song,
                       .exists = true,
                       .lamp = 0};
  song.chart.emplace();
  unplayed.rows.push_back(std::move(song));
  auto values = projectMusicSelectProperties(settings, unplayed, runtime);
  require(values.booleans.at(5) && values.booleans.at(100),
          "an existing unplayed SongBar is playable and not played");
  unplayed.rows.front().presentation.lamp = 1;
  unplayed.rows.front().score.emplace();
  values = projectMusicSelectProperties(settings, unplayed, runtime);
  require(!values.booleans.at(100),
          "a SongBar with a non-NoPlay clear is not unplayed");
}

void testArchiveActionsDoNotActivateRandomSelectSkinLayers() {
  for (const auto variant : {0, 1, 2}) {
    MusicSelectBarManagerSnapshot bars;
    MusicSelectBar archive;
    archive.id = {variant == 1 ? "action:unzip-all-archives" : "archive:/charts/song.7z"};
    archive.kind = skin::MusicSelectBarKind::Executable;
    archive.title = variant == 1 ? "Unzip All (2)" : "song.7z";
    archive.selectable = variant != 2;
    archive.presentation = {.kind = archive.kind, .exists = variant != 2};
    if (variant != 1) {
      archive.chart.emplace();
      archive.chart->solidArchive = true;
      archive.chart->unavailable = variant == 2;
      archive.chart->meta.BmsPath = "/charts/song.7z";
      archive.chart->meta.Genre = "Solid archive";
      archive.chart->meta.Artist = "Solid archive: unzip to browse charts";
    }
    bars.rows.push_back(std::move(archive));
    const auto values = projectMusicSelectProperties(AppSettings{}, bars, {});
    require(!values.booleans.at(1030) && !values.booleans.at(1031),
            "archive actions never activate random-select text or character layers");
    require(values.booleans.at(1) && !values.booleans.at(2) && !values.booleans.at(5),
            "archive actions use non-playable folder presentation without becoming songs");
    const bool songCharacter = values.booleans.at(2) || values.booleans.at(1030) || values.booleans.at(1031);
    const bool folderCharacter = values.booleans.at(1) || values.booleans.at(1030) || values.booleans.at(1031);
    require(!songCharacter && folderCharacter,
            "Litone12's two SD-character predicates enable exactly the folder placement");
    require(values.strings.at(10) == bars.rows.front().title &&
                values.strings.at(12) == bars.rows.front().title,
            "archive and Unzip All titles remain visible even without chart-title metadata");
    if (variant != 1) {
      require(values.strings.at(14) == "Solid archive: unzip to browse charts" &&
                  values.strings.at(16) == values.strings.at(14),
              "archive descriptions remain visible through both artist properties");
    }
    require(bars.rows.front().kind == skin::MusicSelectBarKind::Executable &&
                (variant == 2 || musicSelectIsSolidArchiveAction(bars.rows.front()) ||
                 musicSelectIsUnzipAllAction(bars.rows.front())),
            "skin projection preserves native archive action dispatch");
  }

  MusicSelectBarManagerSnapshot random;
  random.rows.push_back({.kind = skin::MusicSelectBarKind::Executable,
                         .title = "[RANDOM] RANDOM SELECT",
                         .presentation = {.kind = skin::MusicSelectBarKind::Executable,
                                          .exists = true}});
  const auto values = projectMusicSelectProperties(AppSettings{}, random, {});
  require(values.booleans.at(1030) && values.booleans.at(5) && !values.booleans.at(1),
          "real random-select ExecutableBars keep their Beatoraja skin flags");
  require(!values.booleans.at(2) && values.strings.at(10).empty() &&
              values.strings.at(12).empty(),
          "random rows suppress ordinary title text so the authored random label does not overlap");
}

void testProjectsDirectoryAndFinishedRanking() {
  AppSettings settings;
  MusicSelectBar folder;
  folder.kind = skin::MusicSelectBarKind::Folder;
  folder.title = "Folder";
  folder.presentation.kind = skin::MusicSelectBarKind::Folder;
  folder.presentation.folderLampCounts = {1, 2, 3, 4, 5, 6,
                                           7, 8, 9, 10, 11};
  MusicSelectBarManagerSnapshot bars;
  bars.rows.push_back(std::move(folder));
  MusicSelectPropertyRuntimeSnapshot runtime;
  runtime.irOnline = true;
  runtime.ranking.state = MusicSelectRankingState::Finish;
  runtime.ranking.complete = true;
  runtime.ranking.rank = 12;
  runtime.ranking.totalPlayers = 34;
  runtime.ranking.offset = 1;
  runtime.ranking.pendingDurationMillis = 4'200;
  runtime.ranking.clearCounts = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
  runtime.ranking.entries.push_back(
      {.name = "Hidden", .score = 1, .rank = 2});
  runtime.ranking.entries.push_back(
      {.name = "Top", .score = 999, .rank = 1});

  const auto values =
      projectMusicSelectProperties(settings, bars, runtime);
  require(values.booleans.at(1) && !values.booleans.at(2) &&
              values.integers.at(300) == 66 &&
              values.integers.at(320) == 1 &&
              values.integers.at(330) == 11,
          "DirectoryBar lamp totals use the exact folder ranges");
  require(values.booleans.at(51) && !values.booleans.at(50) &&
              !values.booleans.at(603) && !values.booleans.at(604) &&
              values.integers.at(179) == 12 &&
              values.integers.at(180) == 34 &&
              values.integers.at(220) == 5 &&
              values.integers.at(380) == 999 &&
              values.integers.at(390) == 1 &&
              values.strings.at(120) == "Top",
          "finished RankingData projects selector IR state and first row");
  require(values.rates.at(8) == 1.0 / 34.0,
          "ranking position divides the offset by the remote total player count");
}

void testProjectsDelayedSelectedSongInformation() {
  AppSettings settings;
  MusicSelectBarManagerSnapshot bars;
  (void)selectedSong(bars);
  SkinGameplayChartGraphState information{
      .mainBpm = 154.75,
      .normalKeyNotes = 421,
      .longKeyNotes = 34,
      .normalScratchNotes = 27,
      .longScratchNotes = 5,
      .peakDensity = 17.42,
      .endDensity = 9.05,
      .averageDensity = 12.999,
      .totalGauge = 313.75,
  };
  MusicSelectPropertyRuntimeSnapshot runtime;
  runtime.selectedSongInformation = &information;
  const auto values = projectMusicSelectProperties(settings, bars, runtime);
  require(values.integers.at(92) == 154 &&
              values.integers.at(350) == 421 &&
              values.integers.at(351) == 34 &&
              values.integers.at(352) == 27 &&
              values.integers.at(353) == 5 &&
              values.integers.at(360) == 17 &&
              values.integers.at(361) == 42 &&
              values.integers.at(362) == 9 &&
              values.integers.at(363) == 5 &&
              values.integers.at(364) == 12 &&
              values.integers.at(365) == 99 &&
              values.integers.at(368) == 313,
          "delayed SongInformation replaces selected chart metadata with "
          "Beatoraja's integer and decimal-part properties");
  require(std::abs(values.floats.at(360) - static_cast<float>(17.42)) <
                  0.000001 &&
              std::abs(values.floats.at(362) - static_cast<float>(9.05)) <
                  0.000001 &&
              std::abs(values.floats.at(367) - static_cast<float>(12.999)) <
                  0.000001 &&
              std::abs(values.floats.at(368) - static_cast<float>(313.75)) <
                  0.000001,
          "delayed SongInformation uses Java float conversion for selector "
          "density properties");
}

void testLargeReadViewProjectsAbsoluteSelectionAndFolderStatistics() {
  AppSettings settings;
  auto rows = std::make_shared<std::vector<MusicSelectBar>>(10'000);
  rows->back() = {.kind = skin::MusicSelectBarKind::Folder,
                  .title = "Last directory",
                  .presentation = {.kind = skin::MusicSelectBarKind::Folder}};
  rows->back().presentation.folderLampCounts[6] = 12'345;
  MusicSelectBarManagerReadView view{.rows = *rows,
                                     .selectedIndex = 9999,
                                     .directoryText = "Parent > ",
                                     .rowOwner = rows};
  const auto values = projectMusicSelectProperties(settings, view, {});
  require(std::abs(values.rates.at(1) - 0.9999) < 0.000001 &&
              values.strings.at(10) == "Last directory" &&
              values.strings.at(1000) == "Parent > " &&
              values.integers.at(300) == 12'345 &&
              values.integers.at(326) == 12'345 &&
              values.booleans.at(1),
          "properties read the actual selected row and full list scroll extent");
}

void testPagedReadViewProjectsWithoutMaterializingRows() {
  class Provider final : public MusicSelectRowProvider {
  public:
    mutable int reads = 0;
    MusicSelectBar bar{.kind = skin::MusicSelectBarKind::Song,
                       .title = "Last paged song",
                       .presentation = {.kind = skin::MusicSelectBarKind::Song,
                                        .title = "Last paged song"}};
    std::size_t size() const noexcept override { return 100'000; }
    std::shared_ptr<MusicSelectRowProvider> clone() const override {
      return std::make_shared<Provider>(*this);
    }
    const MusicSelectBar &at(std::size_t index) const override {
      require(index == 99'999, "properties request only the selected page");
      ++reads;
      return bar;
    }
    std::optional<std::size_t> indexOf(const MusicSelectBarId &) const override {
      return std::nullopt;
    }
    std::pair<std::string, std::string> configure(
        const std::string &mode, const std::string &difficulty,
        const std::string &) override { return {mode, difficulty}; }
  };
  const auto provider = std::make_shared<Provider>();
  MusicSelectBarManagerReadView view{.selectedIndex = 99'999,
                                     .rowProvider = provider};
  const auto values = projectMusicSelectProperties(AppSettings{}, view, {});
  require(std::abs(values.rates.at(1) - 0.99999) < 0.000001 &&
              values.strings.at(10) == "Last paged song" && provider->reads <= 2,
          "paged properties use logical count and selected row without a vector");
  MusicSelectBarManagerSnapshot owned{.selectedIndex = 99'999,
                                      .rowProvider = provider};
  const auto ownedValues = projectMusicSelectProperties(AppSettings{}, owned, {});
  require(ownedValues.strings.at(10) == "Last paged song",
          "owned snapshots retain their indexed provider during projection");
}

} // namespace

int main(int argc, char **argv) {
  testSelectedScorePercentageProperties();
  testCourseGraphRatesUseCourseNotes();
  testArchiveActionsDoNotActivateRandomSelectSkinLayers();
  testPagedReadViewProjectsWithoutMaterializingRows();
  testProjectsSelectedSongAndPlayerConfiguration();
  testProjectsEffectiveBackgroundWithoutChangingPreferences();
  testProjectsDirectoryAndFinishedRanking();
  testProjectsDelayedSelectedSongInformation();
  testProjectsExactBarClassConditions();
  testProjectsCourseContract();
  testSelectedSongClearIsIndependentOfBestExAttempt();
  testUnavailableSongRatesStayZeroWithoutNotes();
  testLargeReadViewProjectsAbsoluteSelectionAndFolderStatistics();
  return music_select_runtime_ledger_assertions::finish(
      argc, argv, "music_select_property_projection_tests", failures,
      "music-select property projection assertion(s) failed",
      "music-select property projection tests passed");
}
