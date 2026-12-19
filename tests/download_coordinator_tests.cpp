#include "downloads/DownloadCoordinator.h"
#include "downloads/DownloadLibraryDelivery.h"
#include "../yoga/lib/nlohmann/json.hpp"
#include <cassert>
#include <condition_variable>
#include <fstream>
#include <future>
#include <random>

using namespace downloads;
using namespace std::chrono_literals;
static Request request(const std::filesystem::path &root) {
  Request r;
  r.url = r.displayUrl = "https://example.com/song.zip";
  r.archiveName = "song.zip";
  r.libraryRoot = root / "library";
  return r;
}

static void testRetireOldestIndexedDownload(const std::filesystem::path &root) {
  const auto directory = root / "history";
  const auto installed = root / "library/song.bms";
  std::filesystem::create_directories(installed.parent_path());
  std::ofstream(installed) << "installed";
  {
    JobStore store(directory);
    auto job = store.submit(request(root));
    for (const auto state : {State::Transferring, State::Downloaded, State::Importing, State::Complete}) {
      job.state = state;
      if (state == State::Complete) {
        job.result = BmsSearchResult{.status = BmsSearchResult::Status::Downloaded, .outputPath = installed};
        job.libraryAcknowledged = true;
      }
      assert(store.update(job));
      job = *store.get(job.id);
    }
  }
  // Seed a nearly full history in one write, including older protected jobs.
  const auto manifest = directory / "jobs.json";
  auto document = nlohmann::json::parse(std::ifstream(manifest));
  auto &rows = document.at("jobs");
  const auto seed = rows.front();
  const auto id = [](int order) { return std::to_string(1000 + order) + std::string(28, '0'); };
  rows.clear();
  for (int i = 1; i <= 255; ++i) {
    auto row = seed;
    row["id"] = id(i);
    row["order"] = i;
    if (i == 1) row["libraryAcknowledged"] = false;
    if (i == 2) row["state"] = State::Failed;
    if (i == 3) row["state"] = State::Cancelled;
    if (i == 4) row["state"] = State::NeedsAttention;
    if (i == 5) row["publicationPrepared"] = true;
    if (i == 6) row["decision"] = BmsSearchPendingArtifactDecision::Keep;
    if (i == 7) row["libraryError"] = "indexing failed";
    rows.push_back(std::move(row));
  }
  std::swap(rows.at(7), rows.at(8)); // Order of submission survives a shuffled manifest.
  std::ofstream(manifest) << document.dump();
  const auto old = directory / id(8);
  std::filesystem::rename(directory / seed.at("id").get<std::string>(), old);
  std::ofstream(old / "archive.zip") << "private copy";
  const auto staging = directory / "imports" / id(8);
  std::filesystem::create_directories(staging);
  bool failCleanup = true;
  CoordinatorHooks hooks;
  hooks.cleanup = [&](const Job &job) {
    assert(job.id == id(8));
    if (failCleanup) throw std::runtime_error("staging busy");
    std::filesystem::remove_all(staging);
  };
  {
    DownloadCoordinator service(directory, hooks);
    service.submit(request(root));
    assert(service.jobs().size() == 256 && service.get(id(8)));
    assert(importedLibraryPath(*service.get(id(8))) == installed);
    const auto entries = std::distance(std::filesystem::directory_iterator(directory), {});
    bool rejected = false;
    try { service.submit(request(root)); } catch (const std::runtime_error &) { rejected = true; }
    assert(rejected && service.get(id(8)) && std::filesystem::exists(old / "archive.zip"));
    assert(std::distance(std::filesystem::directory_iterator(directory), {}) == entries);
    failCleanup = false;
    const auto next = service.submit(request(root));
    assert(next.order == 257 && service.jobs().size() == 256);
    assert(!service.get(id(8)) && !std::filesystem::exists(old) && !std::filesystem::exists(staging));
    assert(std::filesystem::exists(installed));
    const std::byte token[]{std::byte{1}};
    assert(!service.saveResumeData(id(8), 0, token) && !std::filesystem::exists(old));
  }
  JobStore restarted(directory);
  for (int i = 1; i <= 9; ++i) assert(restarted.get(id(i)).has_value() == (i != 8));
  assert(restarted.jobs().back().order == 257);
  assert(restarted.submit(request(root)).order == 258);
  assert(!restarted.get(id(9)) && restarted.get(id(10)) && std::filesystem::exists(installed));
}

static void testFullHistoryCallbacks(const std::filesystem::path &directory, nlohmann::json document) {
  auto &rows = document.at("jobs");
  auto &indexed = rows.front();
  auto &active = rows.at(1);
  const auto transfer = active.at("id").get<std::string>();
  const auto library = indexed.at("id").get<std::string>();
  indexed["libraryAcknowledged"] = false;
  indexed["result"] = active.at("result");
  indexed["result"]["outputPath"] = indexed["result"]["artifact"]["destinationPath"];
  indexed["result"]["artifact"] = nullptr;
  active["state"] = State::Transferring;
  active["revision"] = 9; // The next checkpoint needs another digit.
  active["result"] = nullptr;
  active.erase("publicationPrepared");
  constexpr auto limit = 4 * 1024 * 1024;
  rows.back()["message"].get_ref<std::string &>().append(limit - document.dump().size(), 'x');
  std::ofstream(directory / "jobs.json") << document.dump();

  {
    // Background expiration stops the native task even if its message does
    // not fit. Late callbacks must not bring that attempt back to life.
    int cancelled = 0, finished = 0;
    CoordinatorHooks expiry;
    expiry.cancelTransfer = [&](const Job &job) { assert(job.id == transfer); ++cancelled; };
    expiry.finishActivity = [&](const Job &job, bool success) {
      assert(job.id == transfer && !success);
      ++finished;
    };
    DownloadCoordinator service(directory, expiry);
    service.setForeground(true);
    service.interrupt(transfer, 0, "Paused in background. Retry when the app is open.");
    assert(cancelled == 1 && finished == 1 && !service.isCurrentTransfer(transfer, 0));
    service.transferFailed(transfer, 0, "Late cancellation callback");
    assert(finished == 1 && service.get(transfer)->state == State::Failed);
    assert(!service.error().empty());
    assert(service.forget(rows.back().at("id").get<std::string>()));
    assert(service.retry(transfer) && service.error().empty());
    assert(service.get(transfer)->attempt == 1);
  }
  std::ofstream(directory / "jobs.json") << document.dump();
  {
    DownloadCoordinator service(directory, {});
    assert(service.cancel(transfer));
    const auto saved = JobStore(directory).get(transfer);
    assert(saved && saved->state == State::Cancelled && saved->revision == 10);
  }
  std::ofstream(directory / "jobs.json") << document.dump();
  {
    DownloadCoordinator service(directory, {});
    service.interrupt(transfer, 0, "Runtime expired");
    assert(!service.error().empty() && service.forget(transfer));
    assert(!JobStore(directory).get(transfer));
  }
  std::ofstream(directory / "jobs.json") << document.dump();

  int reports = 0;
  CoordinatorHooks hooks;
  hooks.reportProgress = [&](const Job &) { ++reports; };
  DownloadCoordinator service(directory, hooks);
  service.setForeground(true);
  // The native delegates cancel on exceptions from a progress callback.
  service.transferProgress(transfer, 0, 2000000, 4000000);
  service.transferProgress(transfer, 0, 2000001, 4000000);
  assert(reports == 1 && service.isCurrentTransfer(transfer, 0));
  assert(service.get(transfer)->downloadedBytes == 2000000 && service.get(transfer)->totalBytes == 4000000);

  int enqueued = 0;
  LibraryDeliveryState status = LibraryDeliveryState::Failed;
  DownloadLibraryDelivery delivery([&](const Job &) { return ++enqueued; },
                                   [&](std::uint64_t) { return status; });
  delivery.poll(service);
  delivery.poll(service);
  delivery.poll(service);
  assert(enqueued == 1 && !service.get(library)->libraryError.empty());
  assert(!service.forget(library));
  assert(service.forget(rows.back().at("id").get<std::string>()));
  assert(service.retry(library));
  status = LibraryDeliveryState::Complete;
  delivery.poll(service);
  const auto manifest = directory / "jobs.json";
  std::filesystem::rename(manifest, directory / "saved.json");
  std::filesystem::create_directory(manifest); // Fail the acknowledgement after indexing.
  delivery.poll(service);
  assert(enqueued == 2 && service.get(library)->persistenceBlocked && !service.forget(library));
  std::filesystem::remove(manifest);
  std::filesystem::rename(directory / "saved.json", manifest);
  assert(service.retry(library));
  delivery.poll(service);
  delivery.poll(service);
  assert(enqueued == 3 && service.get(library)->libraryAcknowledged);
  assert(service.get(library)->state == State::Complete && service.error().empty());
  service.transferProgress(transfer, 0, 4000000, 4000000);
  assert(reports == 2 && JobStore(directory).get(transfer)->downloadedBytes == 4000000);
}

static void testFullHistoryRecovery(const std::filesystem::path &root) {
  const auto directory = root / "recovery";
  const auto manifest = directory / "jobs.json";
  std::string transfer, publication;
  {
    JobStore store(directory);
    transfer = store.submit(request(root)).id;
    publication = store.submit(request(root)).id;
    for (const auto state : {State::Transferring, State::Downloaded, State::Importing}) {
      auto job = *store.get(publication);
      job.state = state;
      if (state == State::Importing) {
        job.publicationPrepared = true;
        job.result = BmsSearchResult{.pendingArtifact = BmsSearchPendingArtifact{
            .sourcePath = store.archivePath(publication), .destinationPath = root / "library/song.zip"}};
      }
      assert(store.update(job));
    }
    std::ofstream(store.archivePath(transfer)) << std::string(1000, 'x');
  }
  auto document = nlohmann::json::parse(std::ifstream(manifest));
  auto &rows = document.at("jobs");
  auto failed = rows.front();
  failed["request"]["url"] = "https://example.com/" + std::string(14000, 'a');
  failed["request"]["displayUrl"] = failed["request"]["url"];
  failed["state"] = State::Failed;
  for (int i = 0; i < 128; ++i) {
    failed["id"] = std::string(28, '0') + std::to_string(1000 + i);
    failed["order"] = i + 3;
    rows.push_back(failed);
  }
  const auto interrupted = rows.at(1);
  rows.at(1)["state"] = State::NeedsAttention;
  rows.front()["state"] = State::Complete;
  rows.front()["libraryAcknowledged"] = true;
  constexpr auto limit = 4 * 1024 * 1024;
  const auto padding = limit - 4 - document.dump().size();
  for (std::size_t i = 0; i < 128; ++i)
    rows.at(i + 2)["message"] = std::string(padding / 128 + (i < padding % 128), 'x');
  testFullHistoryCallbacks(directory, document);
  std::ofstream(manifest) << document.dump();
  {
    // Replacing the only eligible row would leave one byte for both counters and the handoff.
    DownloadCoordinator service(directory, {});
    bool full = false;
    try { service.submit(request(root)); } catch (const HistoryFull &) { full = true; }
    assert(full && service.get(transfer) && std::filesystem::exists(service.archivePath(transfer)));
  }
  // Legacy manifests may already have consumed that space before a process death.
  rows.front()["state"] = State::Transferring;
  rows.front()["libraryAcknowledged"] = false;
  rows.at(1) = interrupted;
  rows.back()["message"].get_ref<std::string &>() += "x";
  std::ofstream(manifest) << document.dump();
  assert(std::filesystem::file_size(manifest) == limit - 2);
  for (int reopen = 0; reopen != 2; ++reopen) {
    CoordinatorHooks hooks;
    hooks.startTransfer = [](const Job &, const auto &) { assert(false && "must reuse the archive"); return std::string{}; };
    DownloadCoordinator service(directory, hooks);
    service.setForeground(true);
    assert(!service.error().empty() && !service.isCurrentTransfer(transfer, 0));
    assert(service.get(transfer)->state == State::Failed && !service.tryReserveMaintenance());
    assert(service.get(publication)->persistenceBlocked && !service.forget(publication));
    if (!reopen) continue;
    assert(service.forget(rows.back().at("id").get<std::string>()));
    assert(service.retry(transfer));
    assert(service.get(transfer)->downloadedBytes == 1000 && service.get(transfer)->totalBytes == 1000);
    assert(service.get(publication)->persistenceBlocked && service.retry(publication));
    assert(service.error().empty() && !service.tryReserveMaintenance());
  }
  JobStore restarted(directory);
  assert(restarted.get(transfer)->state == State::Downloaded);
  const auto job = *restarted.get(publication);
  assert(job.state == State::Downloaded && job.decision == BmsSearchPendingArtifactDecision::Keep);
  assert(job.result->pendingArtifact->destinationPath == root / "library/song.zip");
}

static void testLongDiagnostics(const std::filesystem::path &root) {
  const auto directory = root / "long-diagnostics";
  const std::string prefix(8191, 'x');
  const std::string message = prefix + "曲" + prefix + "曲";
  std::string imported, failed;
  {
    std::promise<bool> finished;
    auto completion = finished.get_future();
    CoordinatorHooks hooks;
    hooks.startTransfer = [](const Job &, const auto &) { return std::string{}; };
    hooks.importArchive = [&](const Job &, const auto &, auto &, auto, auto) {
      return BmsSearchResult{.status = BmsSearchResult::Status::Downloaded,
                             .message = message, .outputPath = root / "library/song"};
    };
    hooks.finishActivity = [&](const Job &job, bool success) {
      if (job.id == imported) finished.set_value(success);
    };
    DownloadCoordinator service(directory, hooks);
    service.setForeground(true);
    service.enableImports(true);
    imported = service.submit(request(root)).id;
    const auto file = root / "completed";
    std::ofstream(file) << "archive";
    assert(service.acceptFile(imported, 0, file));
    assert(completion.wait_for(5s) == std::future_status::ready && completion.get());
    assert(service.get(imported)->state == State::Complete);
    assert(service.setLibraryError(imported, message));
    failed = service.submit(request(root)).id;
    service.transferFailed(failed, 0, message);
    assert(service.error().empty());
  }
  DownloadCoordinator reopened(directory, {});
  const auto job = reopened.get(imported);
  assert(job && job->state == State::Complete && job->result && job->libraryError == prefix);
  assert(!job->message.empty() && job->message.size() <= 16384 &&
         job->message == job->result->message && message.starts_with(job->message));
  assert(reopened.get(failed)->state == State::Failed && reopened.get(failed)->message == prefix);
}

int main() {
  const auto root = std::filesystem::temp_directory_path() /
      ("asobms-download-coordinator-" + std::to_string(std::random_device{}()));
  testRetireOldestIndexedDownload(root);
  testFullHistoryRecovery(root);
  testLongDiagnostics(root);
  std::vector<std::string> started, stopped;
  CoordinatorHooks hooks;
  hooks.startTransfer = [&](const Job &job, const auto &) {
    started.push_back(job.id);
    return std::string{};
  };
  hooks.cancelTransfer = [&](const Job &job) { stopped.push_back(job.id); };
  {
    std::promise<void> removing, release;
    auto released = release.get_future();
    CoordinatorHooks resumeHooks;
    resumeHooks.startTransfer = [](const Job &, const auto &) { return std::string{}; };
    resumeHooks.cleanup = [&](const Job &) { removing.set_value(); released.wait(); };
    DownloadCoordinator service(root / "resume-removal", resumeHooks);
    service.setForeground(true);
    const auto job = service.submit(request(root));
    service.transferFailed(job.id, job.attempt, "interrupted");
    const std::string token = "resume token";
    const auto data = std::as_bytes(std::span(token.data(), token.size()));
    assert(service.saveResumeData(job.id, job.attempt, data));
    assert(!service.saveResumeData(job.id, job.attempt + 1, data));
    const auto directory = service.jobPath(job.id);
    assert(std::filesystem::exists(directory / "resume.data"));
    auto forgotten = std::async(std::launch::async, [&] { return service.forget(job.id); });
    removing.get_future().wait();
    auto lateResume = std::async(std::launch::async, [&] { return service.saveResumeData(job.id, job.attempt, data); });
    release.set_value();
    assert(forgotten.get() && !lateResume.get());
    assert(!std::filesystem::exists(directory));
  }
  {
    DownloadCoordinator service(root, hooks);
    const auto a = service.submit(request(root));
    const auto b = service.submit(request(root));
    assert(started.empty()); // A background launch cannot admit a new user job.
    service.setForeground(true);
    assert(started == std::vector<std::string>{a.id});
    assert(service.cancel(a.id));
    assert(stopped == std::vector<std::string>{a.id});
    assert(started == (std::vector<std::string>{a.id, b.id}));
    const auto file = root / "system-download";
    std::ofstream(file) << "archive";
    assert(!service.acceptFile(a.id, a.attempt, file));
    assert(service.get(a.id)->state == State::Cancelled);
    assert(service.acceptFile(b.id, b.attempt, file));
    assert(service.get(b.id)->state == State::Downloaded);
    assert(std::filesystem::file_size(service.archivePath(b.id)) == 7);
  }
  {
    DownloadCoordinator service(root, hooks);
    const auto jobs = service.jobs();
    assert(jobs[0].state == State::Cancelled);
    assert(jobs[1].state == State::Downloaded);
    assert(started.size() == 2); // Reopening must not redownload a completed file.
    hooks.importArchive = [&](const Job &, const auto &path, std::atomic_bool &cancelled,
                               auto, auto) {
      assert(!cancelled);
      assert(std::filesystem::file_size(path) == 7);
      return BmsSearchResult{.status = BmsSearchResult::Status::Downloaded,
                             .outputPath = root / "library/song"};
    };
  }
  {
    DownloadCoordinator service(root, hooks);
    service.setForeground(true);
    service.enableImports(true);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.jobs()[1].state != State::Complete && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    assert(service.jobs()[1].state == State::Complete);
    assert(service.readyForLibrary().size() == 1);
    const auto id = service.readyForLibrary()[0].id;
    int enqueued = 0;
    LibraryDeliveryState status = LibraryDeliveryState::Pending;
    DownloadLibraryDelivery delivery([&](const Job &) { return ++enqueued; },
        [&](std::uint64_t) { return status; });
    delivery.poll(service); delivery.poll(service);
    assert(enqueued == 1 && service.readyForLibrary().size() == 1);
    status = LibraryDeliveryState::Failed;
    delivery.poll(service); delivery.poll(service);
    assert(enqueued == 1 && !service.get(id)->libraryError.empty());
    assert(service.retry(id));
    status = LibraryDeliveryState::Pending;
    delivery.poll(service);
    assert(enqueued == 2);
    status = LibraryDeliveryState::Complete;
    delivery.poll(service);
    assert(service.readyForLibrary().empty());
    assert(!service.cancel(id));
  }
  {
    DownloadCoordinator service(root, hooks);
    service.setForeground(true);
    const auto job = service.submit(request(root));
    const auto queued = service.submit(request(root));
    assert(service.get(queued.id)->state == State::Queued);
    service.interrupt(job.id, job.attempt, "Runtime expired");
    assert(service.get(job.id)->state == State::Failed);
    assert(!service.setContinuedProcessing(job.id, job.attempt, true));
    assert(!service.isCurrentTransfer(job.id, job.attempt));
    assert(service.get(queued.id)->state == State::Transferring);
    service.transferFailed(job.id, job.attempt, "Late cancellation callback");
    assert(service.get(queued.id)->state == State::Transferring);
    service.cancel(queued.id);
    assert(service.retry(job.id));
    assert(service.get(job.id)->attempt == job.attempt + 1);
    // A delayed iOS task enumeration can deliver the old attempt after Retry.
    const auto stopCount = stopped.size();
    assert(!service.setContinuedProcessing(job.id, job.attempt, true));
    assert(service.setContinuedProcessing(job.id, job.attempt + 1, true));
    assert(!service.setContinuedProcessing(job.id, job.attempt, false));
    service.interrupt(job.id, job.attempt, "Previous runtime expired");
    assert(service.isCurrentTransfer(job.id, job.attempt + 1));
    assert(stopped.size() == stopCount);
    service.cancel(job.id);
  }
  {
    std::promise<void> entered, released;
    auto wait = released.get_future();
    hooks.importArchive = [&](const Job &, const auto &, std::atomic_bool &cancelled, auto, auto) {
      entered.set_value();
      wait.wait();
      assert(cancelled);
      return BmsSearchResult{.status = BmsSearchResult::Status::DownloadFailed};
    };
    DownloadCoordinator service(root, hooks);
    service.setForeground(true);
    const auto job = service.submit(request(root));
    const auto file = root / "system-completed";
    std::ofstream(file) << "archive";
    service.acceptFile(job.id, job.attempt, file);
    service.enableImports(true);
    assert(entered.get_future().wait_for(5s) == std::future_status::ready);
    service.interrupt(job.id, job.attempt, "Runtime expired");
    released.set_value();
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.get(job.id)->state == State::Importing && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    assert(service.get(job.id)->state == State::NeedsAttention);
    assert(std::filesystem::is_regular_file(service.archivePath(job.id)));
  }
  {
    CoordinatorHooks follow;
    follow.startTransfer = [](const Job &, const auto &) { return std::string{}; };
    follow.continueTransfer = [](const Job &, const auto &) { return std::string("https://files.example/confirmed.zip"); };
    follow.importArchive = [](const Job &, const auto &, auto &, auto, auto) {
      assert(false && "confirmation response must not enter the archive importer");
      return BmsSearchResult{};
    };
    DownloadCoordinator service(root / "continuation", follow);
    service.setForeground(true);
    auto input = request(root);
    input.headers = {{"Cookie", "session=private"}};
    const auto job = service.submit(input);
    const auto file = root / "confirmation";
    std::ofstream(file) << "confirmation page";
    assert(service.acceptFile(job.id, 0, file));
    service.enableImports(true);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.get(job.id)->attempt == 0 && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    const auto continued = service.get(job.id);
    assert(continued->attempt == 1);
    assert(continued->transferUrl == "https://files.example/confirmed.zip");
    assert(transferRequest(*continued).headers.empty());
    assert(continued->request.url == input.url);
    assert(!service.acceptFile(job.id, 0, file));
    service.cancel(job.id);
  }
  {
    CoordinatorHooks transport;
    int starts = 0;
    transport.startTransfer = [&](const Job &, const auto &) { ++starts; return std::string{}; };
    DownloadCoordinator service(root / "rejected", transport);
    service.setForeground(true);
    auto input = request(root);
    input.url = "https://pixeldra.in/api/file/abcd1234?download";
    const auto job = service.submit(input);
    service.transferFailed(job.id, 0, "HTTP rejected", 403);
    assert(service.get(job.id)->state == State::Failed);
    assert(service.get(job.id)->attempt == 0 && starts == 1);
    assert(transferRequest(*service.get(job.id)).url == input.url);

  }
  {
    CoordinatorHooks handoff;
    int starts = 0;
    handoff.startTransfer = [&](const Job &, const auto &) { ++starts; return std::string{}; };
    auto directory = root / "handoff-failure";
    DownloadCoordinator service(directory, handoff);
    service.setForeground(true);
    const auto job = service.submit(request(root));
    auto manifest = directory / "jobs.json";
    std::filesystem::rename(manifest, directory / "saved.json");
    std::filesystem::create_directory(manifest); // force atomic manifest replacement to fail
    auto file = root / "handoff-complete";
    std::ofstream(file) << "archive";
    try { service.acceptFile(job.id, 0, file); } catch (const std::exception &) {}
    assert(service.get(job.id)->state == State::Failed);
    assert(!service.isCurrentTransfer(job.id, 0));
    assert(std::filesystem::exists(service.archivePath(job.id)));
    std::filesystem::remove(manifest);
    std::filesystem::rename(directory / "saved.json", manifest);
    assert(service.retry(job.id));
    assert(service.get(job.id)->state == State::Downloaded);
    assert(starts == 1 && service.error().empty());
  }
  {
    CoordinatorHooks mismatch;
    bool cleaned = false;
    mismatch.startTransfer = [](const Job &, const auto &) { return std::string{}; };
    mismatch.cleanup = [&](const Job &) { cleaned = true; };
    mismatch.importArchive = [](const Job &, const auto &, auto &, auto, auto) {
      return BmsSearchResult{.status = BmsSearchResult::Status::HashMismatch,
          .pendingArtifact = BmsSearchPendingArtifact{}};
    };
    DownloadCoordinator service(root / "cancel-artifact", mismatch);
    service.setForeground(true);
    const auto job = service.submit(request(root));
    auto file = root / "mismatch-file"; std::ofstream(file) << "archive";
    service.acceptFile(job.id, 0, file); service.enableImports(true);
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.get(job.id)->state != State::NeedsAttention && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    assert(service.get(job.id)->state == State::NeedsAttention);
    assert(service.cancel(job.id));
    assert(service.forget(job.id) && cleaned);
    assert(!service.get(job.id));
  }
  {
    std::promise<void> entered, release;
    auto released = release.get_future();
    std::atomic<int> imports = 0;
    std::promise<void> nextImport;
    CoordinatorHooks maintenance;
    maintenance.startTransfer = [](const Job &, const auto &) { return std::string{}; };
    maintenance.importArchive = [&](const Job &, const auto &, auto &, auto, auto prepare) {
      if (++imports == 1) {
        assert(prepare(BmsSearchPendingArtifact{}));
        entered.set_value();
        released.wait();
        return BmsSearchResult{.status = BmsSearchResult::Status::DownloadFailed};
      }
      nextImport.set_value();
      return BmsSearchResult{.status = BmsSearchResult::Status::Downloaded, .outputPath = root / "installed"};
    };
    maintenance.resolveArtifact = [&](const auto &, auto, auto &, auto) {
      return BmsSearchResult{.status = BmsSearchResult::Status::Downloaded, .outputPath = root / "installed"};
    };
    DownloadCoordinator service(root / "maintenance", maintenance);
    service.setForeground(true);
    service.enableImports(true);
    const auto start = [&] {
      const auto job = service.submit(request(root));
      const auto file = root / "maintenance-completed";
      std::ofstream(file) << "archive";
      assert(service.acceptFile(job.id, job.attempt, file));
      return job;
    };
    const auto first = start();
    assert(entered.get_future().wait_for(5s) == std::future_status::ready);
    assert(!service.tryReserveMaintenance() && "active publication must finish before maintenance can own library paths");
    release.set_value();
    auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.get(first.id)->state == State::Importing && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    assert(service.get(first.id)->publicationPrepared);
    assert(!service.tryReserveMaintenance() && "an unfinished publication must be recovered before maintenance");
    while (!service.retry(first.id) && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    while (service.get(first.id)->state != State::Complete && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    assert(service.get(first.id)->state == State::Complete);
    assert(service.tryReserveMaintenance());
    assert(!service.tryReserveMaintenance());
    const auto second = start();
    service.enableImports(true); // The main loop cannot undo the reservation.
    auto next = nextImport.get_future();
    assert(next.wait_for(20ms) == std::future_status::timeout);
    assert(service.get(second.id)->state == State::Downloaded && imports == 1);
    service.releaseMaintenance();
    assert(next.wait_for(5s) == std::future_status::ready);
  }
  for (const bool keep : {false, true}) {
    std::atomic<int> admissions = 0, imports = 0, transfers = 0;
    std::promise<void> finished;
    CoordinatorHooks runtime;
    runtime.startTransfer = [&](const Job &, const auto &) { ++transfers; return std::string{}; };
    runtime.beginImport = [&](const Job &) { ++admissions; };
    runtime.importArchive = [&](const Job &, const auto &, auto &, auto, auto) {
      const int count = ++imports;
      assert(admissions == count);
      if (count == 1) {
        BmsSearchResult result{.status = BmsSearchResult::Status::HashMismatch};
        if (keep) result.pendingArtifact = BmsSearchPendingArtifact{};
        return result;
      }
      return BmsSearchResult{.status = BmsSearchResult::Status::Downloaded, .outputPath = root / "installed"};
    };
    runtime.resolveArtifact = [&](const Job &, auto decision, auto &, auto) {
      assert(decision == BmsSearchPendingArtifactDecision::Keep && admissions == 2);
      return BmsSearchResult{.status = BmsSearchResult::Status::Downloaded, .outputPath = root / "installed"};
    };
    runtime.finishActivity = [&](const Job &, bool success) { if (success) finished.set_value(); };
    DownloadCoordinator service(root / (keep ? "runtime-keep" : "runtime-retry"), runtime);
    service.setForeground(true); service.enableImports(true);
    const auto job = service.submit(request(root));
    const auto file = root / "runtime-completed";
    std::ofstream(file) << "archive";
    assert(service.acceptFile(job.id, job.attempt, file));
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.get(job.id)->state != State::NeedsAttention && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    bool admitted = false;
    while (!(admitted = keep ? service.decide(job.id, BmsSearchPendingArtifactDecision::Keep) : service.retry(job.id)) &&
           std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    assert(admitted);
    assert(finished.get_future().wait_for(5s) == std::future_status::ready);
    assert(admissions == 2 && transfers == 1);
  }
  {
    const auto directory = root / "interrupted-delete";
    std::string id;
    {
      JobStore store(directory);
      id = store.submit(request(root)).id;
      for (const auto state : {State::Transferring, State::Downloaded, State::Importing}) {
        auto job = *store.get(id);
        job.state = state;
        job.decision = BmsSearchPendingArtifactDecision::Delete;
        job.result = BmsSearchResult{.status = BmsSearchResult::Status::HashMismatch,
            .pendingArtifact = BmsSearchPendingArtifact{}};
        assert(store.update(job));
      }
      // The delete intent is durable, but the process died after removing the
      // retained payload and before saving the completion record.
    }
    std::atomic<int> resolutions = 0, transfers = 0;
    std::promise<void> completed;
    CoordinatorHooks deletion;
    deletion.startTransfer = [&](const auto &, const auto &) { ++transfers; return std::string{}; };
    deletion.importArchive = [](const auto &, const auto &, auto &, auto, auto) {
      assert(false && "a saved deletion must never re-import or re-download");
      return BmsSearchResult{};
    };
    deletion.resolveArtifact = [&](const Job &job, auto decision, auto &, auto) {
      assert(job.result->pendingArtifact && decision == BmsSearchPendingArtifactDecision::Delete);
      if (++resolutions == 1) return BmsSearchResult{.status = BmsSearchResult::Status::DownloadFailed};
      return BmsSearchResult{.status = BmsSearchResult::Status::HashMismatch, .message = "Downloaded files deleted."};
    };
    deletion.finishActivity = [&](const auto &, bool success) { if (success) completed.set_value(); };
    DownloadCoordinator service(directory, deletion);
    service.setForeground(true); service.enableImports(true);
    assert(service.retry(id));
    auto deadline = std::chrono::steady_clock::now() + 5s;
    while (service.get(id)->state != State::NeedsAttention && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    assert(service.get(id)->decision == BmsSearchPendingArtifactDecision::Delete);
    assert(service.get(id)->result->pendingArtifact);
    while (!service.retry(id) && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    assert(completed.get_future().wait_for(5s) == std::future_status::ready);
    assert(service.get(id)->state == State::Complete && service.get(id)->libraryAcknowledged);
    assert(transfers == 0 && resolutions == 2);
  }
  std::filesystem::remove_all(root);
}
