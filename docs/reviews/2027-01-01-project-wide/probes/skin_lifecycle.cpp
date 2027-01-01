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
namespace fs = std::filesystem;

struct RemovalSnapshot final : SkinPackageStoreIoObserver {
  fs::path root;
  fs::path backup;
  mutable std::error_code error;
  void reached(SkinPackageStoreIoOperation op, const fs::path &) const noexcept override {
    if (op != SkinPackageStoreIoOperation::RemovalVisibleRetained) return;
    fs::copy(root / "Documents/Skins", backup / "Documents/Skins", fs::copy_options::recursive, error);
    if (error) return;
    fs::copy(root / "Documents/.skin-removal-staging", backup / "Documents/.skin-removal-staging",
             fs::copy_options::recursive, error);
    if (error) return;
    fs::copy(root / "private", backup / "private", fs::copy_options::recursive, error);
  }
};

int main() {
  const auto root = fs::current_path() / "skin-fixture";
  if (!fs::create_directory(root)) return 1;
  auto roots = deriveSkinStorageRoots(root / "Documents/Skins", root / "private");
  roots.liveSources = true;
  PlayerProfileManager manager(root / "Documents");
  if (!manager.Initialize().ok()) return 2;
  {
  AppSettings settings;
  std::atomic<int> writes = 0;
  std::atomic_bool withhold = false, holdEntered = false;
  ProfileSettingsPersistenceCoordinator owner(manager, settings, {
      .saveAtomic = [&](const fs::path &p, const AppSettings &s, std::string &e) {
        ++writes;
        if (withhold.load()) {
          holdEntered = true;
          for (int i=0; i<5000 && withhold; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
          e = "Simulated write failure";
          return false;
        }
        return AppSettingsStore::Save(p, s, e);
      }});
  auto profile = makeSkinProfileId(manager.activeProfile().id).value();
  auto aliases = createPlatformSkinAliasDetector();
  SkinPackageCatalog catalog(roots.privateCatalog);
  auto removal = std::make_shared<RemovalSnapshot>();
  removal->root = root;
  removal->backup = root / "interrupted";
  fs::create_directories(removal->backup / "Documents");
  SkinPackageStore store(roots, catalog, *aliases, owner, removal);
  if (store.recoverBeforeServiceStart().disposition != SkinRecoveryDisposition::Recovered) return 3;
  SkinResourcePreparationService resources;
  GameplaySkinValidator validator(resources);
  SkinPackageOperationService ops(store, validator);
  SkinCommitCoordinator commits(store, owner);
  SkinDiagnosticHistory history(catalog);
  SkinConfigurationWriteQueue queue;
  GameplaySkinLifecycle lifecycle(roots, ops, history, queue, owner, owner, commits, commits.createClient());
  lifecycle.startAfterProfileInitialization(profile);
  auto source = root / "Pack";
  fs::create_directory(source);
  const auto picked = [&](PlatformDirectoryImportRequest) {
    return platform_document_handoff::detail::StartOperation(
        [source](const std::atomic_bool &) {
          return PlatformDocumentHandoffResult{.status = PlatformDocumentHandoffStatus::Succeeded,
                       .localPath = source, .originalSourceName = source.filename().string(),
                       .temporaryPathKind = PlatformTemporaryPathKind::Directory};
        }, []{});
  };
  GameplaySkinSettingsController ui({
      .operations = ops, .history = history, .profileId = profile,
      .profileOwner = owner, .profileSnapshots = owner, .commits = commits,
      .clientId = commits.createClient(),
      .requestRescan = [&]{ lifecycle.requestRescan(SkinRescanReason::Explicit); },
      .cancelRescan = [&]{ lifecycle.cancelRescan(); },
      .rescanProgress = [&]{ return lifecycle.rescanProgress(); },
      .requestRevalidation = [&](const SkinEntryId &entry){ lifecycle.requestRevalidation(entry); },
      .catalogSnapshot = [&]{ return lifecycle.catalogSnapshot(); },
      .beginFolderHandoff = picked});
  const auto settle = [&](ControllerActionResult result = {.accepted = true}) {
    if (!result.accepted) throw std::runtime_error(result.message.resolve());
    for (int i = 0; i < 10000; ++i) {
      commits.poll();
      lifecycle.poll();
      ui.poll();
      if (ui.snapshot().state != GameplaySkinSettingsState::Busy && lifecycle.presentationReady()) return;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("stalled");
  };
  const auto inspect = [&](const char *event) {
    const auto &s = ui.snapshot();
    const auto selected = gameplaySkinSelectionForTarget(s, *skinTargetTraitForType(0));
    const auto acquisition = lifecycle.acquireForNextChart();
    std::cout << event << " selected=" << selected.hasSelectedEntry
              << " detail=" << (selected.selectedRow != nullptr)
              << " management=" << gameplaySkinManagementEntries(s).size()
              << " ready=" << lifecycle.presentationReady() << " acquired=" << acquisition.has_value()
              << " failed=" << (acquisition.failure ? acquisition.failure->diagnostic.code : "-")
              << " writes=" << writes << " status=" << s.statusMessage << std::endl;
  };
  std::ofstream(source / "play.luaskin") << R"lua(return {type=0, w=1280,h=720,name="Test",
    category={{name="Order",item={"Z","A"}}},
    property={{category="Z",name="First",item={{name="Off",op=10},{name="On",op=11}}},
              {category="A",name="Second",item={{name="Off",op=12},{name="On",op=13}}}},
    offset={{name="Move",id=120,x=true}}})lua";
  settle(ui.beginFolderImport());
  inspect("install");
  const auto entry = ui.snapshot().entries.at(0).entry;
  const auto &category = ui.snapshot().entries.at(0).metadata.categories.at(0);
  std::cout << "declared=Z,A displayed=" << category.items.at(0) << "," << category.items.at(1) << std::endl;
  settle(ui.select(entry));
  inspect("select");
  settle(ui.requestRemoval(entry.package));
  inspect("remove");
  settle(ui.clearGameplayTrait(0));
  inspect("clear");
  settle(ui.select(entry));
  std::ofstream(source / "play.luaskin", std::ios::app) << "\n-- version 2\n";
  settle(ui.beginFolderImport());
  auto actions = gameplaySkinSettingsActionAvailability(ui.snapshot());
  std::cout << "collision ordinary=" << actions.ordinaryActions << " edit=" << actions.canEditPreparedName
            << " cancel=" << actions.canCancel << " install=" << actions.canInstallPrepared << std::endl;
  settle(ui.confirmPreparedImport(PackageCollisionPolicy::Replace));
  inspect("replacement");
  settle(ui.requestRevalidation(entry));
  inspect("revalidate");
  auto edit = ui.setOffset(entry, "Move", {.x=84});
  lifecycle.profileChanged(profile, PresentationOrientation::Portrait);
  ui.profileChanged(profile, commits.createClient(), PresentationOrientation::Portrait);
  settle();
  lifecycle.profileChanged(profile, PresentationOrientation::Landscape);
  ui.profileChanged(profile, commits.createClient(), PresentationOrientation::Landscape);
  settle();
  const auto offset = [&] { return owner.snapshot(profile).settings.entries.at(entry).offsets.at("Move").x; };
  std::cout << "rotate edit accepted=" << edit.accepted << " saved=" << offset() << std::endl;
  settle(ui.setOffset(entry, "Move", {.x=84}));
  std::cout << "control edit saved=" << offset() << std::endl;
  withhold = true;
  auto change = ui.setViewport(entry, {.playAreaZoom=2.f});
  for (int i=0; i<1000 && !holdEntered; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  ui.poll();
  auto zoom = [&]{ return ui.snapshot().entries.at(0).settings.viewport.playAreaZoom; };
  std::cout << "write held=" << holdEntered << " pending=" << zoom();
  withhold = false;
  settle(change);
  std::cout << " actual=" << owner.snapshot(profile).settings.entries.at(entry).viewport.playAreaZoom
            << " projected=" << zoom() << " status=" << ui.snapshot().statusMessage << std::endl;
  auto old = lifecycle.acquireForNextChart();
  if (!old.request) return 4;
  const auto before = owner.snapshot(profile);
  const auto path = roots.visiblePackages / "Pack/play.luaskin";
  lifecycle.profileChanged(profile, PresentationOrientation::Portrait);
  settle();
  lifecycle.profileChanged(profile, PresentationOrientation::Landscape);
  settle();
  inspect("rotate twice");
  std::cout << "equal settings=" << (owner.snapshot(profile).settings == before.settings) << std::endl;
  const auto historyRow = SkinDiagnosticHistoryRecord{.entry = entry,
      .revisionDigest = old->activation.revision.revision().lowercaseSha256,
      .configurationDigest = old->activation.configurationDigest,
      .phase = SkinDiagnosticPhase::Session,
      .diagnostic = {.code="fixture", .message="Synthetic report"}};
  const auto report = [&] {
    history.append(historyRow);
    history.flush();
    catalog.flush();
    std::cout << "history memory=" << history.records().size() << " disk=" << catalog.loadDiagnosticHistory().size() << std::endl;
  };
  report();
  std::ofstream(roots.visiblePackages / "readme.txt") << "notes";
  settle(ui.requestRescan());
  report();
  fs::remove(roots.visiblePackages / "readme.txt");
  std::ofstream(path) << "return {";
  for (int n=1; n<=8; ++n) {
    settle(ui.requestRescan());
    auto active = lifecycle.acquireForNextChart();
    auto valid = active && validator.validate(active->activation.revision.readView(),entry,nullptr,{}).disposition ==
                                SkinValidationDisposition::SelectableGameplay;
    std::cout << "invalid edit scan=" << n << " count=" << ui.snapshot().entries.at(0).diagnostics.size()
              << " active=" << active.has_value() << " valid=" << valid
              << " generation=" << catalog.snapshot()->sourceGeneration << " status=" << ui.snapshot().statusMessage << std::endl;
  }
  source = root / "Broken";
  fs::create_directory(source);
  std::ofstream(source / "bad.luaskin") << "return {";
  settle(ui.beginFolderImport());
  const auto bad = gameplaySkinManagementEntries(ui.snapshot()).at(0);
  auto broken = bad->entry;
  std::cout << "bad import diagnostics=" << bad->diagnostics.size() << " status=" << ui.snapshot().statusMessage << std::endl;
  std::ofstream(roots.visiblePackages / "Broken/bad.luaskin") << "return {type=0,w=1280,h=720,name='Fixed'}";
  auto recheck = ui.requestRevalidation(broken);
  std::cout << "unselected accepted=" << recheck.accepted << " pending=" << !lifecycle.presentationReady() << std::endl;
  settle(recheck);
  std::cout << "still unavailable=" << gameplaySkinManagementEntries(ui.snapshot()).size() << std::endl;
  fs::copy_file(root / "Pack/play.luaskin", path, fs::copy_options::overwrite_existing);
  settle(ui.requestRescan());
  std::cout << "after rescan unavailable=" << gameplaySkinManagementEntries(ui.snapshot()).size() << std::endl;

  std::ofstream(roots.visiblePackages / "Broken/other.luaskin") << "return {";
  settle(ui.requestRescan());
  std::cout << "mixed package management=" << gameplaySkinManagementEntries(ui.snapshot()).size() << std::endl;
  settle(ui.requestRemoval(broken.package));
  std::cout << "remove " << ui.snapshot().statusMessage << " backup error=" << removal->error.value() << std::endl;
  if (removal->error) return 5;
  auto copied = deriveSkinStorageRoots(removal->backup / "Documents/Skins", removal->backup / "private");
  copied.liveSources = true;
  for (int i=0;i<2;++i) {
    SkinPackageCatalog attemptCatalog(copied.privateCatalog);
    SkinPackageStore attempt(copied, attemptCatalog, *aliases, owner);
    auto result = attempt.recoverBeforeServiceStart();
    std::cout << "recovered=" << (result.disposition == SkinRecoveryDisposition::Recovered)
              << " journal=" << fs::exists(copied.privateCatalog / "removal-journal.json")
              << " revisions=" << fs::exists(copied.privateRevisions);
    for (auto &d : result.diagnostics) std::cout << " " << d.code;
    std::cout << std::endl;
  }
  std::uintmax_t heldBytes = 0;
  for (auto &item : fs::recursive_directory_iterator(root / "Documents/.skin-recovery-quarantine"))
    if (item.is_regular_file()) heldBytes += item.file_size();
  std::cout << "replaced/removed file bytes pending restart=" << heldBytes << std::endl;

  const auto count = [&] { return catalog.snapshot()->entries.at(0).validatedConfigurationDigests.size(); };
  for (int i=1; count()<256 && i<270; ++i) {
    settle(ui.setOffset(entry, "Move", {.x=i}));
    if (i==1 || i==100 || count()==256)
      std::cout << "offset=" << offset() << " digests=" << count() << " writes=" << writes << std::endl;
  }
  int start = writes;
  auto changed = ui.setOffset(entry, "Move", {.x=300});
  if (!changed.accepted) return 6;
  for (int i=0; i<1500 && writes-start<6; ++i) {
    commits.poll();
    lifecycle.poll();
    ui.poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::cout << "one change: offset=" << offset() << " digests=" << count() << " writes=" << writes-start
            << " ready=" << lifecycle.presentationReady() << " status=" << ui.snapshot().statusMessage << std::endl;
  inspect("after limit");

  }
  std::atomic<int> writes = 0;
  auto loaded = AppSettingsStore::Load(manager.activePaths().settingsJson);
  if (loaded.status != AppSettingsLoadStatus::Loaded) return 7;
  ProfileSettingsPersistenceCoordinator owner(manager, loaded.settings, {
      .saveAtomic = [&](const fs::path &p, const AppSettings &s, std::string &e) {
        ++writes;
        return AppSettingsStore::Save(p, s, e);
      }});
  auto profile = makeSkinProfileId(manager.activeProfile().id).value();
  auto aliases = createPlatformSkinAliasDetector();
  SkinPackageCatalog catalog(roots.privateCatalog);
  SkinPackageStore store(roots, catalog, *aliases, owner);
  if (store.recoverBeforeServiceStart().disposition != SkinRecoveryDisposition::Recovered) return 8;
  SkinResourcePreparationService resources;
  GameplaySkinValidator validator(resources);
  SkinPackageOperationService ops(store, validator);
  SkinCommitCoordinator commits(store, owner);
  SkinDiagnosticHistory history(catalog);
  SkinConfigurationWriteQueue queue;
  GameplaySkinLifecycle lifecycle(roots, ops, history, queue, owner, owner, commits, commits.createClient());
  lifecycle.startAfterProfileInitialization(profile);
  int readyCount=0;
  for (int i=0; i<1500 && writes<4; ++i) {
    commits.poll();
    lifecycle.poll();
    if (lifecycle.presentationReady()) ++readyCount;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  std::cout << "restart automatic writes=" << writes << " ready checks passed=" << readyCount
            << " digests=" << catalog.snapshot()->entries.at(0).validatedConfigurationDigests.size()
            << " retired path empty=" << fs::is_empty(root / "Documents/.skin-recovery-quarantine") << std::endl;
}
