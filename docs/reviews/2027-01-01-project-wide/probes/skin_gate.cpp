#include "i18n/Localization.h"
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
#include <future>

using namespace skin;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
int main() {
  const auto root = fs::current_path() / "skin-fixture";
  if (!fs::create_directory(root)) return 1;
  auto roots = deriveSkinStorageRoots(root / "Documents/Skins", root / "private");
  roots.liveSources = true;
  PlayerProfileManager manager(root / "Documents");
  if (!manager.Initialize().ok()) return 2;
  AppSettings settings;
  ProfileSettingsPersistenceCoordinator owner(manager, settings);
  auto profile = makeSkinProfileId(manager.activeProfile().id).value();
  auto aliases = createPlatformSkinAliasDetector();
  SkinPackageCatalog catalog(roots.privateCatalog);
  SkinPackageStore store(roots, catalog, *aliases, owner);
  if (store.recoverBeforeServiceStart().disposition != SkinRecoveryDisposition::Recovered) return 3;
  fs::create_directories(roots.visiblePackages / "Broken");
  std::ofstream(roots.visiblePackages / "Broken/bad.luaskin") << "return {";
  fs::create_directories(roots.visiblePackages / "Select");
  std::ofstream(roots.visiblePackages / "Select/pick.json") << R"({"type":5,"w":1280,"h":720,"name":"Select"})";
  SkinResourcePreparationService resources;
  GameplaySkinValidator validator(resources);
  SkinPackageOperationService ops(store, validator);
  SkinCommitCoordinator commits(store, owner);
  SkinDiagnosticHistory history(catalog);
  SkinConfigurationWriteQueue queue;
  GameplaySkinLifecycle lifecycle(roots, ops, history, queue, owner, owner, commits, commits.createClient());
  lifecycle.startAfterProfileInitialization(profile);
  GameplaySkinSettingsController ui({
      .operations = ops, .history = history, .profileId = profile,
      .profileOwner = owner, .profileSnapshots = owner, .commits = commits,
      .clientId = commits.createClient(),
      .requestRescan = [&]{ lifecycle.requestRescan(SkinRescanReason::Explicit); },
      .cancelRescan = [&]{ lifecycle.cancelRescan(); },
      .rescanProgress = [&]{ return lifecycle.rescanProgress(); },
      .requestRevalidation = [&](const SkinEntryId &entry){ lifecycle.requestRevalidation(entry); },
      .catalogSnapshot = [&]{ return lifecycle.catalogSnapshot(); }});
  ui.poll();
  if (!ui.requestRescan().accepted) return 8;
  for (int i=0;i<5000;++i) {
    commits.poll();
    lifecycle.poll();
    ui.poll();
    if (lifecycle.presentationReady() && ui.snapshot().state != GameplaySkinSettingsState::Busy) break;
    std::this_thread::sleep_for(1ms);
  }
  const auto &snapshot = ui.snapshot();
  std::cout << "rows=" << snapshot.entries.size() << " management=" << gameplaySkinManagementEntries(snapshot).size() << std::endl;
  for (const auto &row : snapshot.entries) {
    std::cout << "row=" << row.metadata.displayName << " type=" << row.metadata.skinType
              << " selectable=" << (row.validation==SkinValidationDisposition::SelectableGameplay) << std::endl;
  }
  if (gameplaySkinManagementEntries(snapshot).empty()) return 9;
  std::cout << "music select choices="
            << gameplaySkinSelectionForTarget(snapshot,*skinTargetTraitForType(5)).entries.size() << std::endl;
  auto package = gameplaySkinManagementEntries(snapshot).at(0)->entry.package;
  if (!ui.requestRemoval(package).accepted) return 4;
  const auto removing = i18n::tr("settings.skins.removing_skin_package.progress");
  for (int i=0;i<5000;++i) {
    ui.poll();
    if (ui.snapshot().statusMessage == removing) break;
    std::this_thread::sleep_for(1ms);
  }
  if (ui.snapshot().statusMessage != removing) return 10;
  // A second task on the same serial worker confirms removal has finished.
  auto marker = ops.submitGarbageCollection();
  if (marker.ticket == 0) return 5;
  int attempts=0;
  while (!ops.poll(marker.ticket) && ++attempts<5000) std::this_thread::sleep_for(1ms);
  if (attempts==5000) return 6;
  std::cout << "worker finished, rows=" << catalog.snapshot()->entries.size() << " ui=" << ui.snapshot().statusMessage << std::endl;
  // Exercise the settings branch used after detecting a non-Bluetooth to Bluetooth change.
  if (!settings.selectAudioTimingProfile(true)) return 11;
  std::cout << "route changed=" << settings.bluetoothAudioTimingActive() << std::endl;
  // Use a separate thread only to avoid blocking the UI poll in this experiment.
  std::promise<void> started;
  auto running=started.get_future();
  auto save=std::async(std::launch::async,[&,candidate=settings]() mutable {
    std::string error;
    started.set_value();
    return owner.saveActiveSettingsAndWait(profile,candidate,error);
  });
  running.wait();
  std::cout << "blocked before UI poll=" << (save.wait_for(250ms)==std::future_status::timeout) << std::endl;
  ui.poll();
  std::cout << "completed after UI poll=" << (save.wait_for(2s)==std::future_status::ready)
            << " saved=" << save.get() << " ui=" << ui.snapshot().statusMessage << std::endl;

  int retained=0;
  for (int i=0;i<20;++i) {
    auto ticket=owner.beginSnapshotAllProfiles();
    auto next=owner.beginSnapshotAllProfiles();
    int n=0;
    while (!owner.pollSnapshotAllProfiles(next) && ++n<5000) std::this_thread::sleep_for(1ms);
    if (n==5000) return 7;
    owner.cancelSnapshotAllProfiles(ticket);
    if (auto result=owner.pollSnapshotAllProfiles(ticket); result && result->inventory) ++retained;
  }
  std::cout << "completed snapshots after cancel=" << retained << "/20" << std::endl;
}
