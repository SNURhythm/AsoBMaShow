#define main replay_actions_tests_main
#include "tests/replay_file_action_service_tests.cpp"
#undef main
#include <iostream>

int main() {
  namespace fs = std::filesystem;
  const auto root = fs::current_path() / "replay-cleanup-synthetic";
  if (!fs::create_directory(root)) return 1;
  for (const auto scenario:{"good","corrupt","oversize"}) {
    const auto dir = root/scenario;
    fs::create_directory(dir);
    const auto path = dir/"replays.db";
    {
      ReplayRepository repository(path);
      if (!repository.EnsureSchema()) return 2;
      replay::ReplayFileStore store(dir);
      const auto sample=installResult(repository,store,1,'a');
      const auto file=dir/sample.reference.metadata.relativePath;
      if (std::string_view(scenario)=="corrupt") std::ofstream(file) << "broken";
      if (std::string_view(scenario)=="oversize")
        fs::resize_file(file,replay::kReplayLimits.maxCompressedBytes + 1);
      replay::ReplayFileStore interrupted(dir,{.failAt=[](std::string_view s){return s=="remove-after-quarantine";}});
      replay::ReplayFileActionService service(repository,interrupted);
      auto result=service.remove({.owner=ModernReplayOwnerKind::ChartResult,.attemptId=sample.result.attemptId});
      std::cout << scenario << " changed=" << result.changed << " pending=" << result.cleanupPending << '\n';
    }
    ReplayRepository reopened(path);
    replay::ReplayFileStore store(dir);
    replay::ReplayFileReconciler reconciler({
        .listTombstones=[&]{return replay::loadAgreedModernReplayTombstoneInventory(reopened);},
        .removeTombstonedEntryIfMatches=[&](const auto &m,auto &e){return store.removeIfMatches(m,e);},
        .removeStaleTemporaryFiles=[&](auto cutoff){store.removeStaleTemporaryFiles(cutoff);},
        .listReservations=[&]{return replay::loadAgreedModernReplayPathReservationInventory(reopened);}
    });
    for (int startup=0; startup<2; ++startup) {
      auto report = reconciler.reconcile(std::chrono::system_clock::now()+std::chrono::hours(1));
      std::uintmax_t remaining=0;
      for (auto &f:fs::recursive_directory_iterator(dir/"replay"))
        if (f.path().extension()==".brd") remaining+=fs::file_size(f.path());
      std::cout << "cleanup=" << startup << " failures=" << report.failures.size()
                << " removed=" << report.filesRemoved << " remaining_bytes=" << remaining << '\n';
    }
  }
}
