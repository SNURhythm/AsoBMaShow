#include "goals/FolderGoalStore.h"
#include "music_select/MusicSelectFolderStatusLoader.h"
#include "sqlite3.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <algorithm>
using namespace std::chrono;
using Clock=steady_clock;
static double elapsed(Clock::time_point t) {return duration<double,std::milli>(Clock::now()-t).count();}
int main() {
  for (int n: {1000,10000,100000}) {
    sqlite3 *db=nullptr;
    if (sqlite3_open(":memory:",&db)!=SQLITE_OK) return 1;
    const auto sql=[&](std::string s) { if(sqlite3_exec(db,s.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db)); };
    sql("CREATE TABLE chart_meta(path TEXT PRIMARY KEY,sha256 TEXT,ln_mode INT,total_long_notes INT,total_backspin_notes INT,total_notes INT);"
        "INSERT INTO chart_meta VALUES('/audit/one',printf('%064x',1),0,0,0,100);"
        "CREATE TABLE score_sha256_clear_rank_cache(chart_sha256 TEXT,ln_mode INTEGER,rank INTEGER,PRIMARY KEY(chart_sha256,ln_mode));"
        "CREATE TABLE score_sha256_best_score_cache(chart_sha256 TEXT,ln_mode INTEGER,score INTEGER,max_score INTEGER,PRIMARY KEY(chart_sha256,ln_mode));"
        "WITH RECURSIVE t(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM t WHERE i<"+std::to_string(n)+") INSERT INTO score_sha256_clear_rank_cache SELECT printf('%064x',i),0,200 FROM t;"
        "INSERT INTO score_sha256_best_score_cache SELECT chart_sha256,0,160,200 FROM score_sha256_clear_rank_cache;");
    folder_goals::Projector projector(db); projector.refresh();
    folder_goals::Goal g{.source={.identity="/audit"}};
    std::vector<double> times;
    for (int k=0;k<5;++k) {
      auto start=Clock::now();
      for(int pass=0;pass<2;++pass) {
        auto state=projector.project(g,folder_goals::loadEvidence(db));
        if(state.available!=1 || !state.achieved) return 2;
      }
      times.push_back(elapsed(start));
    }
    std::sort(times.begin(),times.end());
    std::cout<<"evidence "<<n<<" hashes, one member, two reads ms "<<times[2]<<std::endl;
    sqlite3_close(db);
  }
  std::cout<<"bar bytes "<<sizeof(MusicSelectBar)<<std::endl;
  for(int n:{250,500,1000,2000,4000}) {
    std::vector<double> times;
    for (int k=0;k<3;++k) {
      MusicSelectFolderStatusLoader loader;
      std::vector<MusicSelectBar> v(n);
      for(int i=0;i<n;++i){v[i].id.value=std::to_string(i);v[i].kind=skin::MusicSelectBarKind::Folder;}
      auto start=Clock::now();
      loader.request(std::move(v),"",1,[](auto const&){return skin::MusicSelectBarFrame{};});
      int count=0;
      while(count<n && elapsed(start)<10000) {
        count+=loader.takeResults().size();
        std::this_thread::sleep_for(microseconds(150));
      }
      if(count!=n) return 3;
      times.push_back(elapsed(start));
    }
    std::sort(times.begin(),times.end());
    std::cout<<"folder bars "<<n<<" no-op ms "<<times[1]<<std::endl;
  }
}
