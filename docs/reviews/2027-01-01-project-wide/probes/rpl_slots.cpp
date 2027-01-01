#include "scene/CourseGameplaySessionBuilder.h"
#include "music_select/MusicSelectReplaySlots.h"
#include "repositories/SqliteRAII.h"
#include <chrono>
#include <iostream>
#include <fstream>

int main() {
  const auto root=std::filesystem::current_path()/"slot-fixture";
  if (!std::filesystem::create_directory(root)) return 1;
  ChartMetaRecord record;
  record.meta.SHA256=std::string(64,'a');
  record.meta.LnMode=0;
  record.meta.TotalLongNotes=1;
  MusicSelectBar bar;
  bar.courseConstraintJson=R"(["cn"])";
  bar.courseCharts.push_back(record);
  CourseGameplaySessionRequest req;
  req.constraintJson=bar.courseConstraintJson;
  req.selections.longNoteMode="LN";
  req.records=bar.courseCharts;
  const auto chosen=long_note_mode::valueFromId(req.selections.longNoteMode);
  const auto session=buildCourseGameplaySession(req);
  std::string error;
  replay::CoursePathInput input{.stageSha256={record.meta.SHA256},.longNoteMode=session->longNoteMode,
                                .hasUndefinedLongNotes=true,.beatorajaConstraintIds={13}};
  const auto path=replay::pathForStem(*replay::courseStem(input,error),0,error);
  if (!path) return 2;
  std::filesystem::create_directory(root/"replay");
  {std::ofstream output(root/path->relativePath);output << "slot";}
  auto slots=musicSelectCourseReplaySlotPaths(bar,chosen);
  if (!slots) return 3;
  std::cout << "save=" << path->relativePath << " lookup=" << slots->front().relativePath
            << " visible=" << musicSelectExistingCourseReplaySlots(bar,chosen,root)[0]
            << " visible_after_CN=" << musicSelectExistingCourseReplaySlots(bar,session->longNoteMode,root)[0] << '\n';

  ReplayRepository repo(root/"replays.db");
  if (!repo.EnsureSchema()) return 4;
  sqlite3 *raw=nullptr;
  if (sqlite3_open((root/"replays.db").string().c_str(),&raw)!=SQLITE_OK) return 5;
  SqliteConnectionHandle db(raw);
  // Model only the columns consumed by playback slot lookup.
  for(int n:{100,1000,10000}) {
    auto sql=std::string("DELETE FROM modern_replay_files; DELETE FROM modern_chart_results; "
      "WITH RECURSIVE ids(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM ids WHERE i<")+std::to_string(n)+
      ") INSERT INTO modern_chart_results SELECT i,printf('123e4567-e89b-42d3-a456-%012d',i),"
      "'chart.bms','',printf('%064x',i),'Title','',1,10,10,5,0,5,0,0,0,0,0,0,0,80,300,7,2,"
      "'[]',NULL,'{}',printf('%064x',i),1700000000000,'2026-12-26',0 FROM ids;"
      "INSERT INTO modern_replay_files SELECT id,id,NULL,chart_sha256,0,'replay/'||chart_sha256||'.brd',"
      "chart_sha256,123,1,0 FROM modern_chart_results";
    if (auto e=executeSqlite(raw,sql.c_str())) throw std::runtime_error(*e);
    std::vector<double> times;
    for(int i=0;i<3;++i) {
      const auto t=std::chrono::steady_clock::now();
      auto all=repo.ListModernReplayFileReferences();
      if (all.entries.size()!=n) throw std::runtime_error(all.diagnostic);
      auto id=musicSelectChartReplayResultId(all.entries,all.entries.front().reference.identity);
      if (id!=1) return 6;
      times.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count());
    }
    std::sort(times.begin(),times.end());
    std::cout << "slots=" << n << " ms=" << times[1] << '\n';
  }
}
