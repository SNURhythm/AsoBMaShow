#include "DifficultyTableImporter.h"
#include "music_select/MusicSelectRepositoryProjection.h"
#include "scene/CourseGameplaySessionBuilder.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>
namespace fs = std::filesystem;
static void check(bool ok) {
  if (!ok) throw std::runtime_error("fixture setup");
}
int main() {
  const auto db = fs::current_path() / "cat_courses.db";
  check(!fs::exists(db));
  ChartRepository repo(db);
  auto session = repo.OpenSession();
  check(session.has_value());
  for (int i : {1, 2}) {
    bms_parser::ChartMeta m;
    m.Folder = fs::current_path(); m.BmsPath = m.Folder / (std::to_string(i) + ".bms");
    m.Title = i == 1 ? "First" : "Last";
    m.MD5.assign(32, '0' + i); m.SHA256.assign(64, 'a' + i);
    m.TotalNotes = 100; m.KeyMode = 7;
    check(session->InsertChartMeta(m));
  }
  const std::string header = R"({"name":"Demo","symbol":"","course":[
     {"name":"Missing digest","charts":[{"md5":"11111111111111111111111111111111"},
       {"title":"Middle"},{"md5":"22222222222222222222222222222222"}]},
     {"name":"Uninstalled","charts":[{"md5":"11111111111111111111111111111111"},
       {"title":"Middle","md5":"33333333333333333333333333333333"},
       {"md5":"22222222222222222222222222222222"}]}]})";
  const std::string data = R"([{"title":"First","md5":"11111111111111111111111111111111"},
                             {"title":"Last","md5":"22222222222222222222222222222222"}])";
  std::string message;
  auto document = difficulty_table::Parse(header, data, "fixture", message);
  check(document && session->ReplaceDifficultyTable(*document));
  auto tableId = session->SelectDifficultyTables().at(0).id;
  MusicSelectRepositoryMetadata metadata;
  metadata.tables.push_back(MusicSelectRepositoryProjection::loadTableMetadata(*session, tableId, 1).value());
  auto projection = MusicSelectRepositoryProjection{}.project({.metadata = &metadata});
  for (auto &bar : projection.bars) {
    if (bar.kind == skin::MusicSelectBarKind::Hash)
      std::cout << "level=[" << bar.tableLevel << "] title=[" << bar.presentation.title << "]\n";
    if (bar.kind == skin::MusicSelectBarKind::Grade)
      std::cout << bar.title << " stages=" << bar.courseCharts.size()
                << " exists=" << bar.presentation.exists << " courseKeyEmpty=" << bar.courseKey.empty() << '\n';
  }
  auto grouped = difficulty_table::Parse(
      R"({"name":"Grouped","symbol":"*","course":[{"name":"Course *1",
            "md5":["11111111111111111111111111111111","22222222222222222222222222222222"]}]})",
      data, "fixture", message);
  check(grouped && session->ReplaceDifficultyTable(*grouped));
  metadata.tables.at(0) = MusicSelectRepositoryProjection::loadTableMetadata(*session, tableId, 1).value();
  projection = MusicSelectRepositoryProjection{}.project({.metadata = &metadata});
  for (const auto &bar : projection.bars) {
    if (bar.kind != skin::MusicSelectBarKind::Grade) continue;
    // Copy only the scene's naming expression. The parser, projection and builder are real.
    auto game = buildCourseGameplaySession({
      .courseId = bar.courseId,
      .courseKey = bar.courseKey,
      .courseName = bar.courseGroupName.empty() ? bar.title : bar.courseGroupName + " " + bar.title,
      .courseGroupName = bar.courseGroupName,
      .constraintJson = bar.courseConstraintJson,
      .records = bar.courseCharts});
    std::cout << "group=[" << bar.courseGroupName << "] title=[" << bar.title
              << "] session=[" << game->courseName << "]\n";
  }
}
