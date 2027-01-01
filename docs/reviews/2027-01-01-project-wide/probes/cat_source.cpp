#include "DifficultyTableImporter.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
static void check(bool ok) {
  if (!ok) throw std::runtime_error("fixture setup");
}
int main() {
  const auto cwd = fs::current_path();
  const auto db = cwd / "cat_source.db";
  const auto dir = cwd / "tables";
  check(!fs::exists(db) && fs::create_directory(dir));
  ChartRepository repo(db);
  auto session = repo.OpenSession();
  check(session.has_value());
  const std::string header = R"({"name":"Demo","symbol":"*","data_url":"data.json"})";
  const std::string data = R"([{"level":"1","title":"A","md5":"11111111111111111111111111111111"}])";
  std::ofstream(dir / "header.json") << header;
  std::ofstream(dir / "data.json") << data;
  const std::string base = "https://example.invalid/demo/";
  std::string list;
  DifficultyTableImporter importer([&](const std::string &url, std::string *) -> std::optional<std::string> {
    if (url == base + "list.json") return list;
    if (url == base + "header.json") return header;
    if (url == base + "data.json") return data;
    return std::nullopt;
  });
  check(importer.ImportFromDirectory(*session, dir) == 1);
  auto local = session->SelectDifficultyTables().at(0);
  std::string error;
  std::cout << "local source=" << (local.sourceUrl == dir / "header.json")
            << " local update=" << importer.UpdateFromSourceUrl(*session, local.id, &error)
            << " error=" << error << std::endl;
  check(session->DeleteDifficultyTable(local.id));
  std::cout << "after deletion=" << session->SelectDifficultyTables().size() << '\n';
  check(importer.ImportFromDirectory(*session, dir) == 1);
  std::cout << "after rescan=" << session->SelectDifficultyTables().size() << '\n';
  check(session->DeleteDifficultyTable(session->SelectDifficultyTables().at(0).id));
  for (const auto *json : {R"(["header.json"])", R"([{"name":"Demo","url":"header.json"}])",
                           R"(["/demo/header.json"])"}) {
    list = json;
    error.clear();
    bool ok = importer.ImportFromUrl(*session, base + "list.json", &error);
    auto tables = session->SelectDifficultyTables();
    std::cout << "list=" << json << " ok=" << ok << " tables=" << tables.size()
              << " error=" << error << '\n';
    for (auto &t : tables) check(session->DeleteDifficultyTable(t.id));
  }
  error.clear();
  auto duplicate = difficulty_table::Parse(
      R"({"name":"Mixed","symbol":"*","course":[{"name":"Test",
           "charts":[{"md5":"11111111111111111111111111111111"}],
           "md5":["11111111111111111111111111111111"]}]})",
      data, "unused", error);
  check(duplicate.has_value());
  std::cout << "mixed stages=" << duplicate->courses.at(0).charts.size() << '\n';
}
