#include "repositories/ReplayRepository.h"
#include "repositories/ScoreRepository.h"
#include "recap/PlayRecapQuery.h"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

struct Stats {
  long long statements=0, vm=0, scanned=0, historyVm=0;
};
static Stats stats;
static int trace(unsigned,void*,void *p,void*) {
  auto *stmt=static_cast<sqlite3_stmt*>(p);
  if (!stmt) return 0;
  ++stats.statements;
  int steps=sqlite3_stmt_status(stmt,SQLITE_STMTSTATUS_VM_STEP,1);
  stats.vm+=steps;
  stats.scanned+=sqlite3_stmt_status(stmt,SQLITE_STMTSTATUS_FULLSCAN_STEP,1);
  const char *sql=sqlite3_sql(stmt);
  if(sql && std::string_view(sql).find("WITH history AS")!=std::string_view::npos) stats.historyVm+=steps;
  return 0;
}
static int attach(sqlite3 *db,char**,const sqlite3_api_routines*) {
  sqlite3_trace_v2(db,SQLITE_TRACE_PROFILE,trace,nullptr);
  return SQLITE_OK;
}
int main() {
  setenv("TZ","UTC0",1);
  tzset();
  if(sqlite3_auto_extension(reinterpret_cast<void(*)()>(attach))!=SQLITE_OK) return 1;
  for (int n:{1000,10000,50000}) {
    auto path=std::filesystem::current_path()/(std::to_string(n)+".db");
    if(std::filesystem::exists(path)) return 2;
    ScoreRepository repo(path);
    if(!repo.EnsureSchema()) return 3;
    sqlite3 *db=nullptr;
    if(sqlite3_open(path.c_str(),&db)!=SQLITE_OK) return 4;
    auto sql=[&](const std::string &s) {
      if(sqlite3_exec(db,s.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db));
    };
    sql("WITH RECURSIVE t(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM t WHERE i<"+std::to_string(n)+")"
        " INSERT INTO scores(chart_path,chart_md5,chart_sha256,ln_mode,chart_title,score,max_score,max_combo,combo_break,pgreat,great,good,bad,poor,kpoor,fast,slow,final_gauge,clear_type,created_at)"
        " SELECT printf('file/%d.bms',i),printf('%032x',i),printf('%064x',i),0,'old',150,200,40,2,70,10,18,1,1,0,1,2,100,300,'2025-01-01 01:02:03' FROM t");
    sqlite3_close(db);
    auto measure=[&](auto name,auto fn){
      stats={};
      auto start=std::chrono::steady_clock::now();
      auto value=fn();
      auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
      std::cout<<n<<" "<<name<<" result="<<value<<" statements="<<stats.statements<<" vm="<<stats.vm
               <<" fullScan="<<stats.scanned<<" komboHistoryVm="<<stats.historyVm<<" ms="<<ms<<std::endl;
    };
    result_persistence::PendingChartScoreWrite p;
    p.attemptId="123e4567-e89b-42d3-a456-426614174040"; p.replayId=1;
    p.createdAt="2026-07-19 12:00:00";
    p.score.chartSha256=std::string(64,'a'); p.score.chartMd5=std::string(32,'a');
    p.score.chartPath="file/new.bms";
    p.score.chartTitle="New"; p.score.score=150; p.score.maxScore=200;
    p.score.comboBreak=2; p.score.clearType=300; p.score.provenance=ScoreProvenance::Legacy();
    bms_parser::ChartMeta meta;
    meta.SHA256=p.score.chartSha256;meta.MD5=p.score.chartMd5;meta.BmsPath=p.score.chartPath;meta.TotalNotes=100;
    auto start=*recap::parseLocalDate("2026-07-19");
    measure("save",[&]{auto r=repo.SaveProjectedScore(p); if(r.status!=result_persistence::ProjectionStatus::Inserted)
      throw std::runtime_error(r.diagnostic); return true;});
    measure("player",[&]{return repo.LoadPlayerScoreHistory().playCount;});
    measure("best",[&]{return repo.LoadBestScore(meta)->score;});
    measure("lamp",[&]{return repo.LoadBestClearScore(meta)->clearType;});
    measure("chart",[&]{return repo.LoadChartScoreHistory(meta).has_value();});
    measure("recap",[&]{auto summary=repo.LoadPlayRecap({start,start+86400});
      if(!summary.error.empty()) throw std::runtime_error(summary.error); return summary.sections[0].size();});
    measure("recent",[&]{return repo.LoadRecentScoreImprovements(start+45000,1).lamp[0].size();});
  }
}
