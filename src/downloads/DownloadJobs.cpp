#include "DownloadJobs.h"
#include "DownloadUrlPolicy.h"
#include "DownloadPathCodec.h"
#include "../AtomicFile.h"
#include "../ArchiveFile.h"
#include "../RAII.h"
#include "../VersionedJson.h"
#include <algorithm>
#include <limits>
#include <random>
#include <stdexcept>
#include <type_traits>

namespace downloads {
namespace {
using json = nlohmann::json;
// The manifest reserves UINT64_MAX. A write must leave a readable revision.
constexpr auto maxRevision = std::numeric_limits<std::uint64_t>::max() - 1;

// The JSON converter narrows numbers before enum validation. Check the
// original value first, especially for retirement and publication decisions.
template <class T>
T savedNumber(const json &field) {
  using Storage = std::conditional_t<std::is_enum_v<T>, int, T>;
  if (!field.is_number_unsigned() || field.get<std::uint64_t>() >
          static_cast<std::uint64_t>(std::numeric_limits<Storage>::max()))
    throw std::runtime_error("Invalid number in download manifest.");
  return static_cast<T>(field.get<std::uint64_t>());
}
void mapJobPaths(json &record, const DownloadPathCodec &codec, bool encode) {
  const auto map = [&](json &path) { path = encode ? codec.encode(path) : codec.decode(path); };
  map(record.at("request").at("libraryRoot"));
  auto &result = record.at("result");
  if (result.is_null()) return;
  map(result.at("outputPath"));
  for (auto &path : result.at("removedPaths")) map(path);
  auto &artifact = result.at("artifact");
  if (!artifact.is_null())
    for (const auto *key : {"stagingRoot", "sourcePath", "downloadRoot", "destinationPath",
                           "alternateDestinationPath", "originalFilesIndexPath"}) map(artifact.at(key));
}
constexpr std::uintmax_t maxManifestBytes = 4 * 1024 * 1024;
constexpr std::size_t maxJobs = 256;
std::size_t recoverySpace(const Job &job) {
  if (terminal(job.state) || job.state == State::NeedsAttention) return 0;
  // Reserve the remaining decimal digits and the longest automatic handoff
  // message. Progress and recovery consume this space as the fields grow.
  const auto digitsLeft = [](std::uint64_t value) {
    return std::numeric_limits<std::uint64_t>::digits10 + 1 - std::to_string(value).size();
  };
  constexpr auto messageBytes = sizeof(interruptedImportMessage) - 1;
  return digitsLeft(job.revision) + digitsLeft(job.downloadedBytes) + digitsLeft(job.totalBytes) +
      messageBytes - std::min(messageBytes, job.message.size());
}
bool canRetire(const Job &job) {
  return job.state == State::Complete && job.libraryAcknowledged && job.libraryError.empty() &&
      !job.publicationPrepared && !job.decision && !(job.result && job.result->pendingArtifact);
}
bool validId(const std::string &id) {
  return id.size() == 32 && std::all_of(id.begin(), id.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
  });
}
std::string newId() {
  std::random_device random;
  std::string id;
  for (int i = 0; i < 32; ++i) id += "0123456789abcdef"[random() & 15];
  return id;
}
std::string utf8(const std::filesystem::path &path) {
  const auto bytes = path.u8string();
  return {bytes.begin(), bytes.end()};
}
std::filesystem::path pathAt(const json &value, const char *key) {
  const auto text = value.at(key).get<std::string>();
  return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
json policyJson(const storage_management::StoragePolicy &p) {
  return {{"audio", p.audio}, {"bga", p.bga}, {"videoQuality", p.videoQuality},
          {"resolution", p.resolution}, {"maxFps", p.maxFps},
          {"videoCodec", p.videoCodec}, {"reencodeEfficientVideo", p.reencodeEfficientVideo}};
}
storage_management::StoragePolicy readPolicy(const json &j) {
  return {savedNumber<storage_management::AudioAction>(j.at("audio")),
          savedNumber<storage_management::BgaAction>(j.at("bga")),
          savedNumber<storage_management::VideoQuality>(j.at("videoQuality")),
          savedNumber<storage_management::ResolutionCap>(j.at("resolution")),
          savedNumber<int>(j.at("maxFps")),
          savedNumber<storage_management::VideoCodec>(j.at("videoCodec")),
          j.at("reencodeEfficientVideo").get<bool>()};
}
json requestJson(const Request &r) {
  json value{{"url", r.url}, {"displayUrl", r.displayUrl}, {"title", r.title},
             {"archiveName", r.archiveName}, {"expectedHash", r.expectedHash},
             {"storageIdentity", r.storageIdentity}, {"libraryRoot", utf8(r.libraryRoot)},
             {"headers", r.headers}, {"skipUnarchiving", r.skipUnarchiving},
             {"storagePolicy", policyJson(r.storagePolicy)}};
  if (!r.fallbackUrls.empty()) value["fallbackUrls"] = r.fallbackUrls;
  if (!r.browserTransferId.empty()) value["browserTransferId"] = r.browserTransferId;
  return value;
}
Request readRequest(const json &j) {
  Request r;
  j.at("url").get_to(r.url); j.at("displayUrl").get_to(r.displayUrl);
  j.at("title").get_to(r.title); j.at("archiveName").get_to(r.archiveName);
  j.at("expectedHash").get_to(r.expectedHash); j.at("storageIdentity").get_to(r.storageIdentity);
  r.libraryRoot = pathAt(j, "libraryRoot");
  j.at("headers").get_to(r.headers); j.at("skipUnarchiving").get_to(r.skipUnarchiving);
  if (j.contains("fallbackUrls")) j.at("fallbackUrls").get_to(r.fallbackUrls);
  if (j.contains("browserTransferId")) j.at("browserTransferId").get_to(r.browserTransferId);
  r.storagePolicy = readPolicy(j.at("storagePolicy"));
  if (!validRequest(r)) throw std::runtime_error("Invalid saved download request.");
  return r;
}
json artifactJson(const BmsSearchPendingArtifact &a) {
  return {{"kind", a.kind}, {"stagingRoot", utf8(a.stagingRoot)},
          {"sourcePath", utf8(a.sourcePath)}, {"downloadRoot", utf8(a.downloadRoot)},
          {"destinationPath", utf8(a.destinationPath)}, {"archiveName", a.archiveName},
          {"storageKey", a.storageKey}, {"alternateDestinationPath", utf8(a.alternateDestinationPath)},
          {"originalFilesIndexPath", utf8(a.originalFilesIndexPath)}};
}
BmsSearchPendingArtifact readArtifact(const json &j) {
  BmsSearchPendingArtifact a;
  a.kind = savedNumber<BmsSearchPendingArtifactKind>(j.at("kind"));
  if (a.kind != BmsSearchPendingArtifactKind::Archive && a.kind != BmsSearchPendingArtifactKind::ExtractedDirectory)
    throw std::runtime_error("Invalid saved download artifact.");
  a.stagingRoot = pathAt(j, "stagingRoot"); a.sourcePath = pathAt(j, "sourcePath");
  a.downloadRoot = pathAt(j, "downloadRoot"); a.destinationPath = pathAt(j, "destinationPath");
  j.at("archiveName").get_to(a.archiveName); j.at("storageKey").get_to(a.storageKey);
  a.alternateDestinationPath = pathAt(j, "alternateDestinationPath");
  a.originalFilesIndexPath = pathAt(j, "originalFilesIndexPath");
  return a;
}
json resultJson(const BmsSearchResult &r) {
  json removed = json::array();
  for (const auto &p : r.removedPaths) removed.push_back(utf8(p));
  return {{"status", r.status}, {"message", r.message}, {"outputPath", utf8(r.outputPath)},
          {"removedPaths", removed}, {"httpStatus", r.downloadHttpStatus},
          {"artifact", r.pendingArtifact ? artifactJson(*r.pendingArtifact) : json(nullptr)}};
}
BmsSearchResult readResult(const json &j) {
  BmsSearchResult r;
  r.status = savedNumber<BmsSearchResult::Status>(j.at("status"));
  if (r.status < BmsSearchResult::Status::NotFound || r.status > BmsSearchResult::Status::DownloadFailed)
    throw std::runtime_error("Invalid saved download result.");
  j.at("message").get_to(r.message); r.outputPath = pathAt(j, "outputPath");
  j.at("httpStatus").get_to(r.downloadHttpStatus);
  for (const auto &p : j.at("removedPaths")) {
    const auto text = p.get<std::string>();
    r.removedPaths.emplace_back(std::u8string(text.begin(), text.end()));
  }
  if (!j.at("artifact").is_null()) r.pendingArtifact = readArtifact(j.at("artifact"));
  return r;
}
json jobJson(const Job &j) {
  // Keep optional defaults implicit. Expanding every legacy record can make
  // the history grow past its limit even when removing a job.
  json value{{"id", j.id}, {"revision", j.revision}, {"order", j.order},
             {"attempt", j.attempt}, {"state", j.state}, {"request", requestJson(j.request)},
             {"downloadedBytes", j.downloadedBytes}, {"totalBytes", j.totalBytes},
             {"message", j.message}, {"libraryAcknowledged", j.libraryAcknowledged},
             {"result", j.result ? resultJson(*j.result) : json(nullptr)}};
  if (!j.transferUrl.empty()) value["transferUrl"] = j.transferUrl;
  if (j.fallbackIndex) value["fallbackIndex"] = j.fallbackIndex;
  if (j.confirmationUsed) value["confirmationUsed"] = true;
  if (!j.libraryError.empty()) value["libraryError"] = j.libraryError;
  if (j.publicationPrepared) value["publicationPrepared"] = true;
  if (j.decision) value["decision"] = *j.decision;
  return value;
}
Job readJob(const json &j) {
  Job result;
  j.at("id").get_to(result.id);
  result.revision = savedNumber<std::uint64_t>(j.at("revision"));
  result.order = savedNumber<std::uint64_t>(j.at("order"));
  result.attempt = savedNumber<std::uint64_t>(j.at("attempt"));
  result.state = savedNumber<State>(j.at("state"));
  result.request = readRequest(j.at("request"));
  result.downloadedBytes = savedNumber<std::uint64_t>(j.at("downloadedBytes"));
  result.totalBytes = savedNumber<std::uint64_t>(j.at("totalBytes"));
  j.at("message").get_to(result.message); j.at("libraryAcknowledged").get_to(result.libraryAcknowledged);
  if (j.contains("fallbackIndex")) result.fallbackIndex = savedNumber<std::uint32_t>(j.at("fallbackIndex"));
  result.confirmationUsed = j.value("confirmationUsed", false);
  if (result.fallbackIndex > result.request.fallbackUrls.size()) throw std::runtime_error("Invalid fallback index.");
  result.transferUrl = j.value("transferUrl", "");
  if (!result.transferUrl.empty() && !allowedRedirect(result.request.url, result.transferUrl))
    throw std::runtime_error("Invalid saved download continuation.");
  result.libraryError = j.value("libraryError", "");
  result.publicationPrepared = j.value("publicationPrepared", false);
  if (j.contains("decision") && !j.at("decision").is_null()) {
    result.decision = savedNumber<BmsSearchPendingArtifactDecision>(j.at("decision"));
    if (*result.decision != BmsSearchPendingArtifactDecision::Keep &&
        *result.decision != BmsSearchPendingArtifactDecision::Delete)
      throw std::runtime_error("Invalid saved download decision.");
  }
  if (!j.at("result").is_null()) result.result = readResult(j.at("result"));
  if (!validId(result.id) || result.state < State::Queued || result.state > State::Failed ||
      result.revision > maxRevision)
    throw std::runtime_error("Invalid saved download state.");
  return result;
}
bool transition(const Job &old, const Job &next) {
  if (old.request.url != next.request.url || requestJson(old.request) != requestJson(next.request) ||
      old.order != next.order || next.attempt < old.attempt) return false;
  if (old.transferUrl != next.transferUrl &&
      !(((old.state == State::Importing && !old.confirmationUsed && next.confirmationUsed &&
           next.fallbackIndex == old.fallbackIndex) ||
          (old.state == State::Transferring && next.fallbackIndex == old.fallbackIndex + 1 &&
           next.fallbackIndex <= old.request.fallbackUrls.size() &&
           next.transferUrl == old.request.fallbackUrls[next.fallbackIndex - 1])) &&
        next.state == State::Queued && next.attempt == old.attempt + 1 &&
        allowedRedirect(transferRequest(old).url, next.transferUrl))) return false;
  if (old.state == State::Cancelled) return next.state == State::Cancelled;
  if (old.state == State::Complete) return next.state == State::Complete;
  if (next.state == State::Cancelled) return true;
  if (next.state == old.state) return next.attempt == old.attempt;
  switch (old.state) {
  case State::Queued: return next.state == State::Transferring || next.state == State::Failed || next.state == State::NeedsAttention;
  case State::Transferring: return (next.state == State::Queued && next.attempt == old.attempt + 1) || next.state == State::Downloaded || next.state == State::Failed || next.state == State::NeedsAttention;
  case State::Downloaded: return next.state == State::Importing || next.state == State::Failed || next.state == State::NeedsAttention;
  case State::Importing: return (next.state == State::Queued && next.attempt == old.attempt + 1) || next.state == State::Complete || next.state == State::NeedsAttention || next.state == State::Failed || next.state == State::Downloaded;
  case State::NeedsAttention: case State::Failed:
    return (next.state == State::Queued && next.attempt == old.attempt + 1) ||
           next.state == State::Importing || next.state == State::Downloaded || next.state == State::Complete;
  default: return false;
  }
}
}

std::optional<std::filesystem::path> importedLibraryPath(const Job &job) {
  if (job.state != State::Complete || !job.libraryAcknowledged ||
      !job.result || job.result->outputPath.empty()) return std::nullopt;
  return job.result->outputPath;
}

Request transferRequest(const Job &job) {
  auto request = job.request;
  if (!job.transferUrl.empty()) {
    request.url = job.transferUrl;
    if (httpOrigin(request.url) != httpOrigin(job.request.url))
      std::erase_if(request.headers, [](const auto &header) { return header.first != "User-Agent"; });
  }
  return request;
}
bool validRequest(const Request &r) {
  // Retired browser captures and alternate-provider URLs are never admitted.
  if (!r.browserTransferId.empty() || !r.fallbackUrls.empty()) return false;
  if (!httpOrigin(r.url) || (!r.displayUrl.empty() && !httpOrigin(r.displayUrl)) ||
      r.title.size() > 1024 || r.storageIdentity.size() > 16384 ||
      r.archiveName != safeArchiveName(r.archiveName) || r.archiveName.size() > 240 ||
      (!r.libraryRoot.empty() && !r.libraryRoot.is_absolute()) ||
      !storage_management::IsValid(r.storagePolicy) || r.headers.size() > 3) return false;
  if (!r.expectedHash.empty() &&
      ((r.expectedHash.size() != 32 && r.expectedHash.size() != 64) ||
       !std::all_of(r.expectedHash.begin(), r.expectedHash.end(), [](unsigned char c) { return std::isxdigit(c); }))) return false;
  std::vector<std::string> seen;
  for (const auto &[name, value] : r.headers) {
    if ((name != "Cookie" && name != "Referer" && name != "User-Agent") || value.size() > 32768 ||
        std::any_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
        std::find(seen.begin(), seen.end(), name) != seen.end()) return false;
    if (name == "Referer" && !httpOrigin(value)) return false;
    seen.push_back(name);
  }
  return true;
}
bool needsNotification(const Job &job) {
  return job.state != State::Cancelled &&
      (job.state != State::Complete || !job.libraryAcknowledged);
}
bool terminal(State state) { return state == State::Complete || state == State::Cancelled || state == State::Failed; }
const char *stateName(State state) {
  switch (state) {
  case State::Queued: return "Queued";
  case State::Transferring: return "Downloading";
  case State::Downloaded: return "Ready to import";
  case State::Importing: return "Importing";
  case State::NeedsAttention: return "Needs attention";
  case State::Complete: return "Complete";
  case State::Cancelled: return "Cancelled";
  case State::Failed: return "Failed";
  }
  return "Unknown";
}
JobStore::JobStore(std::filesystem::path root, std::function<void(const Job &)> cleanup)
    : root_(std::move(root)), cleanup_(std::move(cleanup)) {
  if (!root_.is_absolute()) throw std::runtime_error("Download storage must be an absolute private path.");
  std::filesystem::create_directories(root_);
  if (std::filesystem::is_symlink(std::filesystem::symlink_status(root_)))
    throw std::runtime_error("Download storage cannot be a symlink.");
  std::filesystem::permissions(root_, std::filesystem::perms::owner_all);
  const auto manifest = root_ / "jobs.json";
  if (!std::filesystem::exists(manifest)) return;
  if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(manifest)) ||
      std::filesystem::file_size(manifest) > maxManifestBytes)
    throw std::runtime_error("Download manifest is invalid or too large.");
  const auto loaded = versioned_json::loadObject(manifest);
  const auto &document = loaded.document;
  if (loaded.status != versioned_json::LoadStatus::Loaded ||
      !document.at("version").is_number_unsigned() ||
      (document.at("version") != 1 && document.at("version") != 2) ||
      !document.at("jobs").is_array() || document.at("jobs").size() > maxJobs)
    throw std::runtime_error("Unsupported download manifest.");
  const DownloadPathCodec codec(root_);
  for (auto record : document.at("jobs")) {
    mapJobPaths(record, codec, false);
    auto job = readJob(record);
    if (std::any_of(jobs_.begin(), jobs_.end(), [&](const auto &other) { return job.id == other.id || job.order == other.order; }))
      throw std::runtime_error("Duplicate saved download identity.");
    jobs_.push_back(std::move(job));
  }
  std::sort(jobs_.begin(), jobs_.end(), [](const auto &a, const auto &b) { return a.order < b.order; });
  for (const auto &job : jobs_) {
    const auto old = jobPath(job.id) / (job.attempt == 0 ? "archive" : "archive." + std::to_string(job.attempt));
    const auto current = archivePath(job.id, job.attempt);
    std::error_code error;
    if (old == current || !std::filesystem::is_regular_file(std::filesystem::symlink_status(old, error))) continue;
    std::string message;
    if (std::filesystem::exists(current) || !atomic_file::renameDurably(old, current, message) ||
        !atomic_file::syncDirectory(current.parent_path(), message))
      throw std::runtime_error("Could not recover the retained archive name.");
  }
}
void JobStore::save(std::vector<Job> &next, std::optional<std::size_t> changed) const {
  const DownloadPathCodec codec(root_);
  json document{{"version", codec.portable() ? 2 : 1}, {"jobs", json::array()}};
  auto &records = document.at("jobs");
  const auto encode = [&](const Job &j) {
    auto record = jobJson(j);
    mapJobPaths(record, codec, true);
    return record;
  };
  std::size_t reserve = 0;
  for (const auto &j : next) {
    records.push_back(encode(j));
    if (changed) reserve += recoverySpace(j);
  }
  auto text = document.dump();
  auto bytes = text.size() + reserve;
  if (bytes > maxManifestBytes && text.size() <= maxManifestBytes && changed && *changed < jobs_.size()) {
    // A legacy history can already lack the reserve. Let it make progress
    // when this update does not increase its projected size.
    const auto &old = jobs_[*changed];
    if (records.at(*changed).dump().size() + recoverySpace(next[*changed]) <=
        encode(old).dump().size() + recoverySpace(old)) bytes = text.size();
  }
  if (next.size() > maxJobs || bytes > maxManifestBytes) {
    // Plan the entire retirement before deleting anything. Jobs are in submission
    // order, and the record being saved must survive its own state transition.
    if (!changed) throw HistoryFull{};
    std::vector<std::size_t> retired;
    for (std::size_t i = 0; i < jobs_.size(); ++i) {
      if (i == *changed || !canRetire(jobs_[i])) continue;
      retired.push_back(i);
      // The changed record remains, so every removed record also drops a comma.
      bytes -= records.at(i).dump().size() + 1;
      if (next.size() - retired.size() <= maxJobs && bytes <= maxManifestBytes) break;
    }
    if (next.size() - retired.size() > maxJobs || bytes > maxManifestBytes) throw HistoryFull{};
    for (auto i = retired.rbegin(); i != retired.rend(); ++i) records.erase(*i);
    text = document.dump();
    removeFiles(retired);
    for (auto i = retired.rbegin(); i != retired.rend(); ++i) next.erase(next.begin() + *i);
  }
  const auto operations = atomic_file::privateFileOperations();
  std::string error;
  if (!atomic_file::writeWithoutBackup(root_ / "jobs.json",
          std::as_bytes(std::span(text.data(), text.size())), error, &operations))
    throw std::runtime_error("Could not save download state: " + error);
}
Job JobStore::submit(Request request) {
  if (!validRequest(request)) throw std::runtime_error("Invalid download request.");
  std::lock_guard lock(mutex_);
  Job job;
  do { job.id = newId(); } while (std::any_of(jobs_.begin(), jobs_.end(), [&](const auto &j) { return j.id == job.id; }));
  if (!jobs_.empty() && jobs_.back().order == std::numeric_limits<std::uint64_t>::max())
    throw std::runtime_error("Download sequence exhausted.");
  job.order = jobs_.empty() ? 1 : jobs_.back().order + 1;
  job.request = std::move(request);
  const auto directory = jobPath(job.id);
  if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Download directory already exists.");
  auto rollback = makeScopeExit([&] {
    std::error_code ignored;
    std::filesystem::remove(directory, ignored);
  });
  std::filesystem::permissions(directory, std::filesystem::perms::owner_all);
  auto next = jobs_;
  next.push_back(job);
  save(next, next.size() - 1);
  jobs_.swap(next);
  rollback.dismiss();
  return job;
}
std::vector<Job> JobStore::jobs() const { std::lock_guard lock(mutex_); return jobs_; }
std::optional<Job> JobStore::get(const std::string &id) const {
  std::lock_guard lock(mutex_);
  const auto found = std::find_if(jobs_.begin(), jobs_.end(), [&](const auto &j) { return j.id == id; });
  return found == jobs_.end() ? std::nullopt : std::optional(*found);
}
bool JobStore::update(Job job) {
  std::lock_guard lock(mutex_);
  const auto found = std::find_if(jobs_.begin(), jobs_.end(), [&](const auto &j) { return j.id == job.id; });
  if (found == jobs_.end() || found->revision != job.revision || !transition(*found, job) ||
      job.message.size() > maxJobMessageBytes || job.revision >= maxRevision) return false;
  ++job.revision;
  auto next = jobs_;
  const std::size_t index = found - jobs_.begin();
  next[index] = std::move(job);
  save(next, index);
  jobs_.swap(next);
  return true;
}
void JobStore::removeFiles(const std::vector<std::size_t> &indices) const {
  // Keep the rows until deletion is durable. After a crash or cleanup failure,
  // removal can be retried even if some directories are already gone.
  for (const auto index : indices) {
    const auto &job = jobs_.at(index);
    if (cleanup_) cleanup_(job);
    std::error_code error;
    std::filesystem::remove_all(jobPath(job.id), error);
    if (error) throw std::runtime_error("Could not remove retained download: " + error.message());
  }
  std::string error;
  if (!atomic_file::syncDirectory(root_, error))
    throw std::runtime_error("Could not remove retained download: " + error);
}
bool JobStore::forget(const std::string &id) {
  std::lock_guard lock(mutex_);
  const auto found = std::find_if(jobs_.begin(), jobs_.end(), [&](const auto &j) { return j.id == id; });
  if (found == jobs_.end() || !terminal(found->state) ||
      found->publicationPrepared ||
      (found->result && found->result->pendingArtifact) ||
      (found->state == State::Complete && !found->libraryAcknowledged)) return false;
  const std::size_t index = found - jobs_.begin();
  removeFiles({index});
  auto next = jobs_;
  next.erase(next.begin() + index);
  save(next);
  jobs_.swap(next);
  return true;
}
std::filesystem::path JobStore::jobPath(const std::string &id) const {
  if (!validId(id)) throw std::runtime_error("Invalid download identity.");
  return root_ / id;
}
std::filesystem::path JobStore::archivePath(const std::string &id, std::uint64_t attempt) const {
  const auto root = jobPath(id);
  const auto job = get(id);
  if (!job) throw std::runtime_error("Download is no longer available.");
  return root / ((attempt == 0 ? "archive" : "archive." + std::to_string(attempt)) +
      archive_file::archiveExtensionFromName(job->request.archiveName));
}
} // namespace downloads
