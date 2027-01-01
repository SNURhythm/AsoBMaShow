#include "ScoreRepositoryInternal.h"
#include "ChartMembershipActivity.h"
#include "../goals/ChartGoal.h"
#include <algorithm>
#include <limits>
#include <stdexcept>

folder_goals::Projector &ScoreRepository::Impl::folderProjector() {
  if (!folderGoalProjector) {
    sqlite3 *raw=nullptr;
    const auto text=chartDatabasePath.u8string();
    const int rc=sqlite3_open_v2(reinterpret_cast<const char *>(text.c_str()),&raw,SQLITE_OPEN_READONLY,nullptr);
    folderGoalCharts.reset(raw);
    if (rc!=SQLITE_OK) { folderGoalCharts.reset(); throw std::runtime_error("Chart library is unavailable."); }
    folderGoalProjector=std::make_unique<folder_goals::Projector>(raw);
  }
  folderGoalProjector->refresh();
  return *folderGoalProjector;
}
folder_goals::PlaySnapshot ScoreRepository::Impl::folderGoalsBeforePlay(std::string_view hash) {
  folder_goals::PlaySnapshot out;
  if (ChartMembershipActivity::active()) return out;
  auto &goals=out.goals;
  goals=folder_goals::load(sessionDatabase);
  if (goals.empty()) return out;
  auto &projection=folderProjector();
  std::map<std::string,bool> contains;
  std::erase_if(goals,[&](const auto &g) {
    auto [it,inserted]=contains.try_emplace(folder_goals::sourceKey(g.source));
    if (inserted) it->second=projection.contains(g.source,hash);
    return !it->second;
  });
  if (goals.empty()) return out;
  out.hash=hash;
  out.evidence=projection.evidenceFor(sessionDatabase,goals);
  out.progress=projection.projectAll(goals,out.evidence);
  return out;
}
std::vector<folder_goals::Goal> ScoreRepository::Impl::folderGoalsAfterPlay(
    folder_goals::PlaySnapshot &before, std::string_view createdAt) {
  std::vector<folder_goals::Goal> out;
  if (before.goals.empty() || ChartMembershipActivity::active()) return out;
  folder_goals::refreshEvidence(sessionDatabase,before.evidence,before.hash);
  SqliteStatementHandle time;
  if (prepareSqliteStatement(sessionDatabase,
      "SELECT CAST(strftime('%s',?1) AS INTEGER)*1000+CAST(substr(strftime('%f',?1),4,3) AS INTEGER)",time)!=SQLITE_OK ||
      !bindSqliteText(time,1,std::string(createdAt)) || sqlite3_step(time)!=SQLITE_ROW || sqlite3_column_type(time,0)==SQLITE_NULL)
    throw std::runtime_error("Cannot read folder goal achievement time.");
  const auto timestamp=sqlite3_column_int64(time,0);
  // Use the same membership snapshot on both sides of this score write.
  const auto progress=folderGoalProjector->projectAll(before.goals,before.evidence);
  for (std::size_t i=0;i<before.goals.size();++i) {
    if (!before.progress[i].achieved && !progress[i].achieved) continue;
    auto goal=before.goals[i];
    if (!goal.achievedAt) {
      goal.achievedAt=std::max<std::int64_t>(goal.setAt,timestamp);
      folder_goals::save(sessionDatabase,goal);
    }
    if (!before.progress[i].achieved) out.push_back(std::move(goal));
  }
  return out;
}
std::optional<folder_goals::GoalProgress> ScoreRepository::PreviewFolderGoal(
    const folder_goals::Goal &goal,std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error="Score storage is unavailable."; return {}; }
  try {
    folder_goals::validate(goal);
    SqliteTransactionHandle tx(impl_->sessionDatabase,"BEGIN",error);
    if (!tx.active()) return {};
    auto &projection=impl_->folderProjector();
    auto progress=projection.project(goal,projection.evidenceFor(impl_->sessionDatabase,std::span(&goal,1)));
    if (!tx.commit(error)) return {};
    return folder_goals::GoalProgress{goal,progress};
  } catch (const std::exception &e) { error=e.what(); return {}; }
}
std::optional<std::vector<folder_goals::GoalProgress>> ScoreRepository::LoadFolderGoals(std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error="Score storage is unavailable."; return {}; }
  try {
    SqliteTransactionHandle tx(impl_->sessionDatabase,"BEGIN IMMEDIATE",error);
    if (!tx.active()) return {};
    auto goals=folder_goals::load(impl_->sessionDatabase);
    std::vector<folder_goals::GoalProgress> out;
    if (!goals.empty()) {
      auto &projection=impl_->folderProjector();
      const auto evidence=projection.evidenceFor(impl_->sessionDatabase,goals);
      const auto projected=projection.projectAll(goals,evidence);
      for (std::size_t i=0;i<goals.size();++i) {
        auto &g=goals[i];
        auto progress=projected[i];
        if (progress.achieved && !g.achievedAt && !ChartMembershipActivity::active()) {
          g.achievedAt=std::max(g.setAt,chart_goals::nowUnixMillis());
          folder_goals::save(impl_->sessionDatabase,g); // History only, never play credit.
        }
        out.push_back({std::move(g),progress});
      }
    }
    if (!tx.commit(error)) return {};
    return out;
  } catch (const std::exception &e) { error=e.what(); return {}; }
}
bool ScoreRepository::SaveFolderGoal(folder_goals::Goal &input,std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error="Score storage is unavailable."; return false; }
  try {
    auto goal=input;
    folder_goals::validate(goal);
    SqliteTransactionHandle tx(impl_->sessionDatabase,"BEGIN IMMEDIATE",error);
    if (!tx.active()) return false;
    const auto goals=folder_goals::load(impl_->sessionDatabase);
    auto previous=std::find_if(goals.begin(),goals.end(),[&](const auto &g){ return folder_goals::key(g)==folder_goals::key(goal); });
    if (!goal.id.empty() && previous==goals.end()) throw std::runtime_error("This folder goal no longer exists.");
    if (previous!=goals.end() && folder_goals::scopeKey(*previous)!=folder_goals::scopeKey(goal))
      throw std::runtime_error("A saved folder goal cannot change its source, LN mode, or goal type.");
    const bool unchanged=previous!=goals.end() && previous->target==goal.target;
    if (previous!=goals.end() && !unchanged && previous->revision==std::numeric_limits<std::int64_t>::max())
      throw std::runtime_error("Folder goal revision limit reached.");
    auto &projection=impl_->folderProjector();
    auto progress=projection.project(goal,projection.evidenceFor(impl_->sessionDatabase,std::span(&goal,1)));
    if (!progress.sourceAvailable || !progress.available) throw std::runtime_error("This folder has no available charts.");
    if (!unchanged && progress.achieved) throw std::runtime_error("Choose a target above your current progress.");
    goal.revision=previous==goals.end() ? 1 : previous->revision+(unchanged ? 0 : 1);
    goal.setAt=unchanged ? previous->setAt : std::max<std::int64_t>(chart_goals::nowUnixMillis(),previous==goals.end() ? 0 : previous->setAt+1);
    goal.achievedAt=unchanged ? previous->achievedAt : 0;
    folder_goals::save(impl_->sessionDatabase,goal);
    if (!tx.commit(error)) return false;
    input=std::move(goal);
    score_repository_detail::IncrementRevision();
    return true;
  } catch (const std::exception &e) { error=e.what(); return false; }
}
bool ScoreRepository::RemoveFolderGoal(const folder_goals::Goal &goal,std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error="Score storage is unavailable."; return false; }
  try {
    SqliteTransactionHandle tx(impl_->sessionDatabase,"BEGIN IMMEDIATE",error);
    if (!tx.active()) return false;
    (void)folder_goals::load(impl_->sessionDatabase); // Do not silently mutate corrupt/future data.
    folder_goals::remove(impl_->sessionDatabase,goal);
    if (!tx.commit(error)) return false;
    score_repository_detail::IncrementRevision(); return true;
  } catch (const std::exception &e) { error=e.what(); return false; }
}
std::vector<folder_goals::Goal> ScoreRepository::TakeFolderGoalAchievements(std::string_view attemptId) {
  std::lock_guard lock(impl_->sessionMutex);
  if (attemptId.empty() || impl_->folderGoalAchievementAttempt!=attemptId) return {};
  impl_->folderGoalAchievementAttempt.clear();
  return std::exchange(impl_->folderGoalAchievements,{});
}
bool ScoreRepository::RemoveAchievedFolderGoals(std::span<const folder_goals::Goal> confirmed,std::string &error) {
  profile_database_activity::WriteGuard guard;
  std::lock_guard lock(impl_->sessionMutex);
  error.clear();
  if (!EnsureSessionDatabaseLocked()) { error="Score storage is unavailable."; return false; }
  try {
    SqliteTransactionHandle tx(impl_->sessionDatabase,"BEGIN IMMEDIATE",error);
    if (!tx.active()) return false;
    auto goals=folder_goals::load(impl_->sessionDatabase);
    std::erase_if(goals,[&](const auto &goal) {
      return std::ranges::none_of(confirmed,[&](const auto &expected) {
        return !expected.id.empty() && goal.id==expected.id && goal.revision==expected.revision &&
            goal.target==expected.target && folder_goals::scopeKey(goal)==folder_goals::scopeKey(expected);
      });
    });
    bool changed=false;
    if (!goals.empty()) {
      auto &projection=impl_->folderProjector();
      const auto progress=projection.projectAll(goals,projection.evidenceFor(impl_->sessionDatabase,goals));
      for (std::size_t i=0;i<goals.size();++i) if (progress[i].achieved) {
        folder_goals::remove(impl_->sessionDatabase,goals[i]);
        changed=true;
      }
    }
    if (!tx.commit(error)) return false;
    if (changed) score_repository_detail::IncrementRevision();
    return true;
  } catch (const std::exception &e) { error=e.what(); return false; }
}
