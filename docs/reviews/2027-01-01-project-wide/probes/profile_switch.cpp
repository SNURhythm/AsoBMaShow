#include "ProfileSessionCoordinator.h"
#include "repositories/ScoreRepository.h"
#include "repositories/ReplayRepository.h"
#include <filesystem>
#include <iostream>

namespace fs=std::filesystem;
int main() {
  for (bool denyRollback : {false,true}) {
    auto root=fs::current_path()/(denyRollback ? "deny" : "control");
    if(!fs::create_directory(root)) return 1;
    bool restoring=false;
    PlayerProfileManager manager(root, {.beforeMigrationPhase=[&](ProfileMigrationPhase phase,std::string &err) {
      if (phase==ProfileMigrationPhase::WriteBootstrap && restoring && denyRollback) {
        err="Simulated write failure";
        return false;
      }
      return true;
    }});
    if(!manager.Initialize().ok()) return 2;
    auto oldPaths=manager.activePaths();
    auto target=manager.createProfile("Other");
    if(!target.ok()) return 3;
    auto id=target.profile->id;
    ScoreRepository scores(oldPaths.scoresDb);
    ReplayRepository replays(oldPaths.replaysDb);
    if(!scores.EnsureSchema() || !replays.EnsureSchema()) return 4;
    ProfileSessionDependencies deps;
    deps.saveSettings=[](auto&&...){return true;};
    deps.saveInput=[](auto&&...){return true;};
    deps.activateProfileServices=[&](auto,auto &,auto &err) {
      restoring=true; err="Simulated service activation failure"; return false;
    };
    AppSettings settings;
    ProfileSessionCoordinator session(manager,scores,replays,{},[](auto &,auto &){return true;},
                                      [](auto &){},{},std::move(deps));
    auto switched=session.switchTo(id,settings);
    std::cout<<"deny="<<denyRollback<<" activated="<<restoring<<" switched="<<switched.ok()
             <<" activeOther="<<(manager.activeProfile().id==id)
             <<" scoresOriginal="<<(scores.GetDatabasePath()==oldPaths.scoresDb)
             <<" replaysOriginal="<<(replays.GetDatabasePath()==oldPaths.replaysDb);
    restoring=false;
    auto retry=session.switchTo(id,settings);
    std::cout<<" retrySuccess="<<retry.ok()<<" activatedAgain="<<restoring
             <<" databaseAgrees="<<(scores.GetDatabasePath()==manager.activePaths().scoresDb)<<std::endl;
  }
}
