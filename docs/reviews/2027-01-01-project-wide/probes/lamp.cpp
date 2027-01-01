#include "kombo/KomboStore.h"
#include "sqlite3.h"
#include "repositories/ReplayRepository.h"
#include "repositories/ScoreRepository.h"
#include "ResultPresentationUtils.h"
#include "recap/ChartMetadata.h"
#include <iostream>
#include <stdexcept>
#include <filesystem>
#include <cstdlib>
int main() {
  setenv("TZ","UTC0",1);
  tzset();
  const auto path=std::filesystem::current_path()/"history.db";
  if(std::filesystem::exists(path)) return 1;
  ScoreRepository repo(path);
  if(!repo.EnsureSchema()) return 2;
  result_persistence::PendingChartScoreWrite p;
  p.attemptId="123e4567-e89b-42d3-a456-426614174040"; p.replayId=1;
  p.createdAt="2026-07-19 12:00:00.000";

  auto save=[&] {
    auto result=repo.SaveProjectedScore(p);
    if(result.status!=result_persistence::ProjectionStatus::Inserted) throw std::runtime_error(result.diagnostic);
  };
  p.score.score=100; p.score.maxScore=200; p.score.comboBreak=2;
  p.score.chartTitle="Assisted";  p.score.chartSha256=std::string(64,'b');p.score.chartMd5=std::string(32,'b');
  p.score.clearType=50;
  ScoreProvenanceBuildInput input;
  input.chartMeta.SHA256=p.score.chartSha256;input.chartMeta.MD5=p.score.chartMd5;
  input.chartMeta.TotalNotes=input.totalNotes=100;
  input.judgeRankSource=JudgeRankSource::Chart;input.sourceJudgeRank=2;
  input.ruleset=RulesetDescriptor::For(GameplayRuleset::LR2);
  input.candidateSelection=gameplay::CandidateSelectionMode::LR2;
  for(auto &context:input.effectiveJudgeContexts) {
    int i=0;
    for(auto j:{PGreat,Great,Good,Bad,Kpoor}) context.windows[i++]={.judgement=j,.earlyMicros=-10000,.lateMicros=10000};
  }
  input.effectiveGaugeTotal=300;input.playback.percent=80;
  p.score.provenance=makeScoreProvenance(input);
  save();
  auto start=*recap::parseLocalDate("2026-07-19");

  auto path2=std::filesystem::current_path()/"charts.db";
  if(std::filesystem::exists(path2)) return 3;
  sqlite3 *charts=nullptr,*scores=nullptr;
  if(sqlite3_open(path2.c_str(),&charts)!=SQLITE_OK || sqlite3_open(path.c_str(),&scores)!=SQLITE_OK) return 4;
  std::string sql="CREATE TABLE difficulty_tables(id INTEGER,source_url TEXT,symbol TEXT);"
    "CREATE TABLE difficulty_table_entries(table_id INTEGER,level TEXT,sha256 TEXT,md5 TEXT,sort_order INTEGER);"
    "INSERT INTO difficulty_tables VALUES(1,'table','t');"
    "INSERT INTO difficulty_table_entries VALUES(1,'1','"+p.score.chartSha256+"','"+p.score.chartMd5+"',1);";
  if(sqlite3_exec(charts,sql.c_str(),nullptr,nullptr,nullptr)!=SQLITE_OK) throw std::runtime_error(sqlite3_errmsg(charts));
  sqlite3_close(charts);
  repo.SetChartDatabasePath(path2);
  kombo::State state;
  kombo::Config cfg;
  for(int rank:{-1,50}) cfg.assignments.push_back({.id=std::to_string(rank),.name="Prior "+std::to_string(rank),
    .levels={{"table","1","T1"}},.eligibleLamp=rank,.targetLamp=300});
  auto day=kombo::localDay(start+86400);
  kombo::configure(state,cfg,day);
  kombo::save(scores,state);
  if (sqlite3_close(scores)!=SQLITE_OK) return 5;
  scores=nullptr;
  std::cout<<"prior selector lamp="<<repo.LoadBestClearRanks().bestRankForHash(p.score.chartSha256,0)<<"\n";
  p.replayId=2; p.attemptId.back()='1'; p.createdAt="2026-07-20 11:00:00";
  input.playback.percent=100;
  p.score.provenance=makeScoreProvenance(input); p.score.score=170; p.score.clearType=300;
  save();
  if(sqlite3_open(path.c_str(),&scores)!=SQLITE_OK) return 6;
  auto loaded=kombo::load(scores);
  for(auto &entry:loaded.days.at(day).assignments)
    std::cout<<entry.requirement.id<<" earned="<<entry.earnedPoints<<"\n";
  sqlite3_close(scores);
}
