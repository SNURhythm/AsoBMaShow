#include "skin/GameplaySkinLifecycle.h"
#include "skin/beatoraja/GameplaySkinValidator.h"
#include "skin/beatoraja/SkinResourceCatalog.h"
#include "skin/package/SkinPathPolicy.h"
#include "scene/GameplaySkinSettingsPresentation.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

using namespace skin;
using namespace std::chrono_literals;
namespace fs=std::filesystem;
int main() {
  auto root=fs::current_path()/"pkg-restart-fixture";
  if (!fs::create_directory(root)) return 1;
  auto backup=root/"restart";
  fs::create_directories(backup/"Documents");
  auto aliases=createPlatformSkinAliasDetector();
  SkinResourcePreparationService resources;
  GameplaySkinValidator validator(resources);
  auto wait=[](SkinPackageOperationService &ops,std::uint64_t ticket) {
    for (int i=0;i<5000;++i) {
      if (auto result=ops.poll(ticket)) return std::move(*result);
      std::this_thread::sleep_for(1ms);
    }
    throw std::runtime_error("No result");
  };
  {
    auto roots=deriveSkinStorageRoots(root/"Documents/Skins",root/"private");
    roots.liveSources=true;
    PlayerProfileManager manager(root/"Documents");
    if (!manager.Initialize().ok()) return 2;
    AppSettings settings;
    ProfileSettingsPersistenceCoordinator owner(manager,settings);
    SkinPackageCatalog catalog(roots.privateCatalog);
    SkinPackageStore store(roots,catalog,*aliases,owner);
    if (store.recoverBeforeServiceStart().disposition != SkinRecoveryDisposition::Recovered) return 3;
    SkinPackageOperationService ops(store,validator);
    auto source=root/"Pack";
    fs::create_directory(source);
    std::ofstream(source/"play.luaskin") << "return {type=0,name='Pack',w=1280,h=720}";
    auto package=*normalizePackageId("Pack").package;
    std::atomic_int cleanup=0;
    auto prepare=ops.submitPrepareFolder(source,package,SkinDeferredCleanup([&]{++cleanup;}));
    auto completion=wait(ops,prepare.ticket);
    auto &result=std::get<PreparePackageResult>(completion.payload);
    if (!result.prepared) return 4;
    auto path=result.prepared->visibleStagingRoot();
    std::cout << "prepared=" << path.filename() << " cleanup=" << cleanup
              << " journal=" << fs::exists(roots.privateCatalog/"publication-journal.json") << '\n';
    // Copy the ordinary state between preparation and publication. No interruption of the app.
    fs::copy(root/"Documents/Skins",backup/"Documents/Skins",fs::copy_options::recursive);
    fs::copy(root/"private",backup/"private",fs::copy_options::recursive);
    if (ops.discardPrepared(std::move(*result.prepared))) return 5;
    wait(ops,ops.submitGarbageCollection().ticket);
    std::cout << "normal discard path remains=" << fs::exists(path) << '\n';

    // The second normal import has the same name as the next generated staging directory.
    auto named=root/"import-2";
    fs::copy(source,named,fs::copy_options::recursive);
    auto second=*normalizePackageId(named.filename().string()).package;
    for (int attempt=1;attempt<=2;++attempt) {
      auto prepared=wait(ops,ops.submitPrepareFolder(named,second,{}).ticket);
      auto &next=std::get<PreparePackageResult>(prepared.payload);
      if (!next.prepared) return 9;
      auto ticket=owner.beginSnapshotAllProfiles();
      std::optional<AllSkinProfileSnapshotsResult> snapshot;
      for (int i=0;i<5000 && !snapshot;++i) {
        snapshot=owner.pollSnapshotAllProfiles(ticket);
        if (!snapshot) std::this_thread::sleep_for(1ms);
      }
      if (!snapshot || !snapshot->inventory) return 10;
      std::cout << "package=" << second.directoryName << " staging=" << next.prepared->visibleStagingRoot().filename()
                << " old packages=" << catalog.snapshot()->packages.size();
      auto done=wait(ops,ops.submitPublish(std::move(*next.prepared),PackageCollisionPolicy::Reject,
                                          std::move(*snapshot->inventory)).ticket);
      auto &published=std::get<PublishPackageResult>(done.payload);
      std::cout << " published=" << published.published;
      for (auto &d : published.diagnostics) std::cout << " " << d.code;
      std::cout << std::endl;
    }
  }
  for (int pass=1;pass<=2;++pass) {
    auto roots=deriveSkinStorageRoots(backup/"Documents/Skins",backup/"private");
    roots.liveSources=true;
    PlayerProfileManager manager(backup/"Documents");
    if (!manager.Initialize().ok()) return 6;
    AppSettings settings;
    ProfileSettingsPersistenceCoordinator owner(manager,settings);
    SkinPackageCatalog catalog(roots.privateCatalog);
    SkinPackageStore store(roots,catalog,*aliases,owner);
    if (store.recoverBeforeServiceStart().disposition != SkinRecoveryDisposition::Recovered) return 7;
    SkinPackageOperationService ops(store,validator);
    std::cout << "restart " << pass << " rows before rescan=" << catalog.snapshot()->entries.size();
    auto ticket=owner.beginSnapshotAllProfiles();
    std::optional<AllSkinProfileSnapshotsResult> snapshot;
    for (int i=0;i<5000 && !snapshot;++i) {
      snapshot=owner.pollSnapshotAllProfiles(ticket);
      if (!snapshot) std::this_thread::sleep_for(1ms);
    }
    if (!snapshot || !snapshot->inventory) return 8;
    wait(ops,ops.submitRescan(std::move(*snapshot->inventory)).ticket);
    auto rows=catalog.snapshot();
    std::cout << " rows after rescan=" << rows->entries.size();
    for (const auto &row : rows->entries) {
      std::cout << " package=" << row.entry.package.directoryName << " usable="
                << (row.validation==SkinValidationDisposition::SelectableGameplay);
    }
    std::cout << '\n';
  }
}
