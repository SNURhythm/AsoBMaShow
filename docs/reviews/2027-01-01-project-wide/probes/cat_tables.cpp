#include "DifficultyTableImporter.h"
#include <filesystem>
#include <iostream>
#include <stdexcept>

int main() {
  namespace fs = std::filesystem;
  const auto path = fs::current_path() / "cat_tables.db";
  if (fs::exists(path)) throw std::runtime_error("use an empty working directory");
  ChartRepository repository(path);
  auto session = repository.OpenSession();
  if (!session) throw std::runtime_error("DB setup failed");
  const std::string header = R"({"name":"Demo","symbol":"*","data_url":"data.json","course":[
      {"name":"One","md5":["11111111111111111111111111111111"]},
      {"name":"Two","md5":["22222222222222222222222222222222"]},
      {"name":"Named *3","md5":["33333333333333333333333333333333"]}]})";
  const std::string valid = R"([{"title":"A","md5":"11111111111111111111111111111111"},
      {"title":"B","md5":"22222222222222222222222222222222","level":"1"}])";
  std::string data = valid;
  const std::string source = "https://example.invalid/table.json";
  DifficultyTableImporter importer([&](const std::string &url, std::string *) -> std::optional<std::string> {
    if (url == source) return header;
    if (url == "https://example.invalid/data.json") return data;
    if (url == "https://example.invalid/list.json")
      return R"(["https://example.invalid/table.json","https://example.invalid/missing.json"])";
    if (url == "https://example.invalid/self.json") return R"(["https://example.invalid/self.json"])";
    return std::nullopt;
  });
  std::string message;
  if (!importer.ImportFromUrl(*session, source, &message)) throw std::runtime_error(message);
  const auto id = session->SelectDifficultyTables().at(0).id;
  auto counts = session->LoadFolderClearDataByLongNoteMode({}, {}).clearMarkCounts[1];
  for (const auto &level : session->SelectDifficultyLevels(id)) {
    const auto key = chart_library::folderKeyForLevel(id, level.level);
    std::cout << key << " size=" << level.chartCount << " counts=" << counts.contains(key) << '\n';
  }
  std::cout << "empty key count=" << counts[""][-1] << '\n';
  for (const auto &g : session->SelectDifficultyCourseGroups(id)) {
    auto courses = session->SelectDifficultyCourses(id, g.groupName);
    ChartMetaQuery q{.courseTableId = id, .courseGroupName = g.groupName};
    std::cout << "group=[" << g.groupName << "] courses=" << courses.size()
              << " stages=" << session->CountChartMeta(q) << '\n';
  }
  for (const auto *url : {"https://example.invalid/list.json", "https://example.invalid/self.json"}) {
    message.clear();
    std::cout << "list success=" << importer.ImportFromUrl(*session, url, &message)
              << " message=" << message << '\n';
  }
  for (const auto *bad : {"{", R"({"error":"backend unavailable"})", "null", "", R"([{"title":"missing"}])"}) {
    data = valid;
    if (!importer.UpdateFromSourceUrl(*session, id)) throw std::runtime_error("fixture reset");
    data = bad;
    message.clear();
    std::cout << "data=[" << data << "] success=" << importer.UpdateFromSourceUrl(*session, id, &message)
              << " remaining=" << session->SelectDifficultyTables().at(0).chartCount << '\n';
  }
}
