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
  p.score.chartSha256=std::string(64,'a'); p.score.chartMd5=std::string(32,'a');
  p.score.score=150; p.score.maxScore=200; p.score.comboBreak=3; p.score.clearType=300;
  p.score.chartTitle="Original";
  p.score.provenance=ScoreProvenance::Legacy();
  auto save=[&] {
    auto saved=repo.SaveProjectedScore(p);
    if(saved.status!=result_persistence::ProjectionStatus::Inserted) throw std::runtime_error(saved.diagnostic);
  };
  save();
  bms_parser::ChartMeta chart;
  chart.SHA256=p.score.chartSha256; chart.MD5=p.score.chartMd5; chart.TotalNotes=100;
  ReplayData replay;
  replay.createdAt="2026-07-20 12:00:00";
  auto before=result_presentation::previousBestForReplayChart(repo,chart,replay);
  ir::IrRemoteScore remote{.remoteUserId=42,.game="bms-7k",.remoteScoreId="id1",.remoteChartId="chart1",
      .chartMd5=chart.MD5,.chartSha256=chart.SHA256,.title="Song",.artist="Artist",.service="Bokutachi",
      .noteCount=100,.score=180,.lampRank=400,.timeAddedUnixMillis=1700000000000LL};
  auto imported=repo.ReplaceImportedIrScores("tachi","https://boku.tachi.ac",1,std::span(&remote,1));
  if(imported.status!=ImportedIrScoreProjectionStatus::Applied) throw std::runtime_error(imported.diagnostic);
  auto after=result_presentation::previousBestForReplayChart(repo,chart,replay);
  auto lamp=result_presentation::previousLampBestForReplayChart(repo,chart,replay);
  std::cout<<"previous before import="<<(before?before->score:-1)<<" after="<<(after?after->score:-1)
           <<" local lamp="<<(lamp?lamp->clearType:-1)<<" repository="<<repo.LoadBestScore(chart)->score<<"\n";
  p.replayId=2; p.attemptId.back()='1'; p.score.chartTitle="Assisted";
  p.score.chartSha256=std::string(64,'b');p.score.chartMd5=std::string(32,'b');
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
  auto recent=repo.LoadRecentScoreImprovements(start+45000,1);
  auto summary=repo.LoadPlayRecap({start,start+86400});
  if(!summary.error.empty()) throw std::runtime_error(summary.error);
  auto hash=p.score.chartSha256;
  std::cout<<"speed 80 lamp="<<repo.LoadBestClearRanks().bestRankForHash(hash,0)
           <<" recent lamp="<<recent.lamp[0].contains(hash)
           <<" recent score="<<recent.score[0].contains(hash)
           <<" recap lamp="<<std::ranges::any_of(summary.sections[0],[&](auto &u){return u.hash==hash;})<<"\n";
  p.score.provenance=ScoreProvenance::Legacy();
  p.replayId=3;p.attemptId.back()='2';p.score.chartTitle="Late";
  p.score.chartSha256=std::string(64,'c');p.score.chartMd5=std::string(32,'c');
  p.score.clearType=300;p.createdAt="2026-07-21 12:00:00.900";save();
  p.replayId=4;p.attemptId.back()='3';p.createdAt="2026-07-21 13:00:00.100";save();
  auto s=repo.LoadPlayRecap({0,*recap::parseLocalDate("2026-07-22")},true);
  std::cout<<"3599.2 second gap, session length in seconds="<<s.range.end-s.range.start<<"\n";
}
