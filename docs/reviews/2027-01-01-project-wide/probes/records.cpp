#include "repositories/ReplayRepository.h"
#include "repositories/ScoreRepository.h"
#include "repositories/ScoreCacheQueries.h"
#include "recap/PlayRecapQuery.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <filesystem>
static long long statements=0,lookups=0,steps=0;
static int trace(unsigned kind,void*,void *p,void*) {
  if(kind==SQLITE_TRACE_PROFILE) {
    ++statements;
    auto *stmt=static_cast<sqlite3_stmt*>(p);
    const std::string_view sql=sqlite3_sql(stmt);
    if(sql.find("FROM scores s WHERE")!=std::string_view::npos) ++lookups;
    steps+=sqlite3_stmt_status(stmt,SQLITE_STMTSTATUS_VM_STEP,1);
  }
  return 0;
}
static int attach(sqlite3 *db,char**,const sqlite3_api_routines*) {
  sqlite3_trace_v2(db,SQLITE_TRACE_PROFILE,trace,nullptr);
  return SQLITE_OK;
}
int main() {
  namespace fs=std::filesystem;
  if(sqlite3_auto_extension(reinterpret_cast<void(*)()>(attach))!=SQLITE_OK) return 1;
  auto path=fs::current_path()/"audit-records.db";
  if(fs::exists(path)) throw std::runtime_error("use an empty working directory");
  ScoreRepository repo(path);
  if(!repo.EnsureSchema()) return 2;
  result_persistence::PendingChartScoreWrite p;
  p.attemptId="123e4567-e89b-42d3-a456-426614174040";
  p.replayId=1;
  p.createdAt="2026-07-19 12:00:00.000";
  p.score.chartPath="audit/same.bms";
  p.score.chartTitle="Old";
  p.score.chartSha256=std::string(64,'a');
  p.score.chartMd5=std::string(32,'a');
  p.score.score=190; p.score.maxScore=200;
  p.score.comboBreak=1; p.score.clearType=300;
  p.score.provenance=ScoreProvenance::Legacy();
  auto saved=repo.SaveProjectedScore(p);
  if(saved.status!=result_persistence::ProjectionStatus::Inserted) throw std::runtime_error(saved.diagnostic);
  bms_parser::ChartMeta chart;
  chart.BmsPath=p.score.chartPath;
  chart.SHA256=std::string(64,'b'); chart.MD5=std::string(32,'b');
  chart.TotalNotes=100;
  auto best=repo.LoadBestScore(chart),clear=repo.LoadBestClearScore(chart);
  auto cache=repo.LoadBestScores().bestFor(chart);
  std::cout<<"replacement best="<<(best?best->score:-1)<<" lamp="<<(clear?clear->clearType:-1)<<" cache="<<(cache?cache->score:-1)<<"\n";
  chart.BmsPath="audit/other.bms";
  std::cout<<"moved replacement best present="<<bool(repo.LoadBestScore(chart))<<"\n";
  p.replayId=2; p.attemptId.back()='1'; p.score.chartPath="audit/ln.bms";
  p.score.chartSha256=std::string(64,'c'); p.score.chartMd5=std::string(32,'c');
  p.score.longNoteMode=1;
  saved=repo.SaveProjectedScore(p);
  if(saved.status!=result_persistence::ProjectionStatus::Inserted) throw std::runtime_error(saved.diagnostic);
  chart_goals::Goal goal;
  goal.chart.SHA256=p.score.chartSha256;goal.chart.MD5=p.score.chartMd5;
  goal.chart.TotalLongNotes=10;goal.chart.TotalNotes=100;goal.longNoteMode=2;goal.target={.lamp=300};
  std::string error;
  const auto preview=repo.PreviewChartGoal(goal,error);
  if(!preview) throw std::runtime_error(error);
  std::cout<<"CN selector="<<repo.LoadBestClearRanks().bestRankFor(goal.chart,2)
           <<" goal lamp="<<(preview->progress.bestClear?preview->progress.bestClear->clearType:-1)
           <<" CN goal accepted="<<repo.SaveChartGoal(goal,error)<<"\n";
  sqlite3 *db=nullptr;
  if(sqlite3_open(path.c_str(),&db)!=SQLITE_OK) return 3;
  auto sql=[&](std::string s) { if(sqlite3_exec(db,s.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(db)); };
  for(int n:{10,100,500}) {
    sql("DELETE FROM chart_goals WHERE sha256 NOT LIKE 'cccc%';"
        "WITH RECURSIVE t(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM t WHERE i<"+std::to_string(n-1)+") INSERT INTO chart_goals(sha256,ln_mode,body) SELECT printf('%064x',i),2,(SELECT body FROM chart_goals LIMIT 1) FROM t");
    statements=lookups=steps=0;
    auto t=std::chrono::steady_clock::now();
    auto index=repo.LoadChartGoalIndex(error);
    if(!index) throw std::runtime_error(error);
    std::cout<<"goal hashes="<<index->modes.size()<<" statements="<<statements<<" best queries="<<lookups<<" ms="<<std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count()<<"\n";
  }
  sqlite3_close(db);
}
