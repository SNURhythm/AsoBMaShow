#include "PlayerProfileManager.h"
#include "AppSettingsStore.h"
#include "sqlite3.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs=std::filesystem;
void require(bool ok) { if (!ok) throw std::runtime_error("profile fixture failed"); }
int main() {
  for (std::string issue : {"one-settings","two-settings","one-lock","two-lock","bootstrap"}) {
    auto root=fs::current_path()/issue;
    require(fs::create_directory(root));
    PlayerProfileManager manager(root);
    require(manager.Initialize().ok());
    auto first=manager.activeProfile().id;
    if (issue.starts_with("two") || issue=="bootstrap") {
      auto second=manager.createProfile("Second");
      require(second.ok() && manager.commitActiveProfile(second.profile->id).ok());
    }
    auto id=manager.activeProfile().id;
    auto paths=manager.activePaths();
    std::string err;
    sqlite3 *db=nullptr;
    std::cout<<issue<<" ";
    if (issue.ends_with("settings")) {
      require(AppSettingsStore::Save(paths.settingsJson,AppSettings{},err));
      auto backup=paths.settingsJson;
      backup+=".bak";
      std::cout<<"backup valid="<<(AppSettingsStore::Load(backup).status==AppSettingsLoadStatus::Loaded)<<" ";
      std::ofstream(paths.settingsJson)<<"{broken";
    } else if (issue.ends_with("lock")) {
      require(sqlite3_open(paths.scoresDb.c_str(),&db)==SQLITE_OK);
      require(sqlite3_exec(db,"PRAGMA journal_mode=DELETE; BEGIN EXCLUSIVE;",nullptr,nullptr,nullptr)==SQLITE_OK);
    } else {
      std::ofstream(root/"active-profile.json")<<"{broken";
    }
    std::cout<<"validate="<<int(manager.validateProfile(id).error)<<" ";
    PlayerProfileManager recovered(root);
    auto result=recovered.Initialize();
    std::cout<<"startup="<<int(result.error)<<" ";
    if(result.ok()) {
      auto recoveredId=recovered.activeProfile().id;
      auto active=[&](auto key){return key==id?"same":key==first?"first":"new";};
      std::cout<<"active="<<active(recoveredId)<<" visible="<<recovered.listProfiles().size();
      if(db) {
        require(sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr)==SQLITE_OK);
        sqlite3_close(db);
        db=nullptr;
        PlayerProfileManager again(root);
        require(again.Initialize().ok());
        std::cout<<" after unlock="<<active(again.activeProfile().id)<<" visible="<<again.listProfiles().size();
      }
      if(issue=="bootstrap") {
        std::ifstream backup(root/"active-profile.json.bak");
        std::string body;
        std::getline(backup,body);
        std::cout<<" damaged backup="<<(body=="{broken");
      }
      std::cout<<" original exists="<<fs::exists(paths.scoresDb);
    }
    if(db) sqlite3_close(db);
    std::cout<<std::endl;
  }
}
