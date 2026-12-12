#include "ir/IrCredentialStore.h"

#include "AtomicFile.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <tuple>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace {

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

class TempDirectory {
public:
  TempDirectory() {
    const auto nonce =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("asobmashow-ir-credentials-" + std::to_string(nonce));
    std::filesystem::create_directories(path_);
  }

  ~TempDirectory() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }

  const std::filesystem::path &path() const { return path_; }

private:
  std::filesystem::path path_;
};

void writeFile(const std::filesystem::path &path, std::string_view contents) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
}

void expectNoBackupArtifacts(const std::filesystem::path &path,
                             std::string_view operation) {
  for (const std::string_view suffix :
       {".bak", ".bak.pending", ".bak.previous"}) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(
        path.string() + std::string(suffix), error);
    const bool missing =
        error == std::errc::no_such_file_or_directory ||
        (!error && status.type() == std::filesystem::file_type::not_found);
    expect(missing,
           std::string(operation) + " removes credential artifact " +
               std::string(suffix));
  }
}

void testMissingSaveLoadReplaceAndRemove() {
  TempDirectory temp;
  const auto path = temp.path() / "ir-credentials.json";
  const auto missing = ir::IrCredentialStore::load(path);
  expect(missing.status == ir::IrCredentialLoadStatus::Missing,
         "missing credential file is normal");
  expect(missing.credentials.apiKeys.empty(),
         "missing credential file returns no keys");

  const auto first = ir::IrCredentialStore::replaceApiKey(
      path, "tachi", "first-device-local-key");
  expect(first.succeeded, "first key replacement creates the file");
  auto loaded = ir::IrCredentialStore::load(path);
  expect(loaded.status == ir::IrCredentialLoadStatus::Loaded,
         "saved credentials load");
  expect(loaded.credentials.apiKeys.at("tachi") ==
             "first-device-local-key",
         "saved API key round trips");

  for (const std::string_view suffix :
       {".bak", ".bak.pending", ".bak.previous"}) {
    writeFile(path.string() + std::string(suffix), "legacy-secret-artifact");
  }
  expect(ir::IrCredentialStore::replaceApiKey(
             path, "tachi", "replacement-device-local-key")
             .succeeded,
         "existing key is replaceable");
  loaded = ir::IrCredentialStore::load(path);
  expect(loaded.credentials.apiKeys.at("tachi") ==
             "replacement-device-local-key",
         "replacement key becomes current");
  expectNoBackupArtifacts(path, "key replacement");

  for (const std::string_view suffix :
       {".bak", ".bak.pending", ".bak.previous"}) {
    writeFile(path.string() + std::string(suffix), "legacy-secret-artifact");
  }
  expect(ir::IrCredentialStore::removeApiKey(path, "tachi").succeeded,
         "key removal succeeds");
  loaded = ir::IrCredentialStore::load(path);
  expect(loaded.status == ir::IrCredentialLoadStatus::Loaded &&
             loaded.credentials.apiKeys.empty(),
         "key removal persists an empty provider map");
  expectNoBackupArtifacts(path, "key removal");
}

void testMalformedFutureAndOversizedFilesFailClosed() {
  TempDirectory temp;
  for (const auto &[name, contents, expected] : {
           std::tuple<std::string_view, std::string_view,
                      ir::IrCredentialLoadStatus>{
               "malformed.json", "{not-json",
               ir::IrCredentialLoadStatus::Invalid},
           {"future.json", R"({"schemaVersion":2,"providers":{}})",
            ir::IrCredentialLoadStatus::FutureVersion},
           {"wrong-shape.json",
            R"({"schemaVersion":1,"providers":{"tachi":{"apiKey":7}}})",
            ir::IrCredentialLoadStatus::Invalid},
           {"concatenated.json", R"({"providers":{}} {"schemaVersion":2})",
            ir::IrCredentialLoadStatus::Invalid},
       }) {
    const auto path = temp.path() / name;
    writeFile(path, contents);
    const auto loaded = ir::IrCredentialStore::load(path);
    expect(loaded.status == expected, "invalid credential file fails closed");
    expect(loaded.credentials.apiKeys.empty(),
           "invalid credential file exposes no partial keys");
  }

  const auto truncatedPath = temp.path() / "truncated.json";
  writeFile(truncatedPath, R"({"providers":{"tachi":{"apiKey":"private-sentinel)");
  const auto truncated = ir::IrCredentialStore::load(truncatedPath);
  expect(truncated.status == ir::IrCredentialLoadStatus::Invalid &&
             !truncated.diagnostics.empty(),
         "truncated credential reports a parse failure");
  for (const auto &message : truncated.diagnostics) {
    expect(message.find("private-sentinel") == std::string::npos,
           "parser diagnostics never include the unfinished secret");
  }

  const auto nulPath = temp.path() / "nul.json";
  writeFile(nulPath, std::string("{}") + '\0' + "garbage");
  expect(!ir::IrCredentialStore::replaceApiKey(nulPath, "tachi", "new-key")
              .succeeded,
         "an embedded NUL cannot hide trailing data during credential rotation");

  const auto manyPath = temp.path() / "providers.json";
  std::string providers = R"({"providers":{)";
  for (int i = 0; i < 65; ++i) {
    if (i != 0) {
      providers += ',';
    }
    providers += "\"provider" + std::to_string(i) + R"(":{"apiKey":"key"})";
  }
  writeFile(manyPath, providers + "}}");
  const auto many = ir::IrCredentialStore::load(manyPath);
  expect(many.status == ir::IrCredentialLoadStatus::Invalid &&
             many.credentials.apiKeys.empty(),
         "read and write limits agree before migrating any provider");

  const auto oversizedPath = temp.path() / "oversized.json";
  writeFile(oversizedPath,
            std::string(ir::IrCredentialStore::kMaximumFileBytes + 1, 'x'));
  expect(ir::IrCredentialStore::load(oversizedPath).status ==
             ir::IrCredentialLoadStatus::Invalid,
         "oversized credential file fails before parsing");
}

void testKeyAndProviderValidationDoesNotLeakSecrets() {
  TempDirectory temp;
  const auto path = temp.path() / "ir-credentials.json";
  const std::string secret = "sentinel-api-key-that-must-not-be-diagnosed";
  for (const auto result : {
           ir::IrCredentialStore::replaceApiKey(path, "tachi", ""),
           ir::IrCredentialStore::replaceApiKey(
               path, "tachi",
               std::string(ir::IrCredentialStore::kMaximumApiKeyBytes + 1,
                           's')),
           ir::IrCredentialStore::replaceApiKey(path, "bad/provider", secret),
       }) {
    expect(!result.succeeded, "invalid key update is rejected");
    expect(result.diagnostic.find(secret) == std::string::npos,
           "write diagnostic does not echo API key material");
  }
  expect(!std::filesystem::exists(path),
         "invalid key updates do not create a credential file");

  const std::string maximumKey(ir::IrCredentialStore::kMaximumApiKeyBytes,
                               'k');
  expect(ir::IrCredentialStore::replaceApiKey(path, "tachi", maximumKey)
             .succeeded,
         "a key at the four KiB limit is accepted");
}

void testMissingRemovalCleansLegacyCredentialArtifacts() {
  TempDirectory temp;
  const auto path = temp.path() / "ir-credentials.json";
  const std::string sentinel = "sentinel-secret-from-legacy-backup";
  for (const std::string_view suffix :
       {".bak", ".bak.pending", ".bak.previous", ".tmp"}) {
    writeFile(path.string() + std::string(suffix), sentinel);
  }

  const auto removed = ir::IrCredentialStore::removeApiKey(path, "tachi");
  expect(removed.succeeded,
         "removing a missing credential cleans legacy artifacts");
  expectNoBackupArtifacts(path, "missing credential removal");
  expect(!std::filesystem::exists(path),
         "missing credential removal does not create a canonical file");
  expect(std::filesystem::is_empty(temp.path()),
         "missing credential removal leaves no secret-bearing files");
}

void testWhitespaceAndControlBytesAreRejectedOnSaveAndLoad() {
  TempDirectory temp;
  const std::array invalidKeys = {
      std::pair{std::string_view("leading-space"), std::string(" leading")},
      std::pair{std::string_view("trailing-space"), std::string("trailing ")},
      std::pair{std::string_view("newline"), std::string("line\nbreak")},
      std::pair{std::string_view("control"),
                std::string("key") + static_cast<char>(0x01) + "value"},
      std::pair{std::string_view("del"),
                std::string("key") + static_cast<char>(0x7f) + "value"},
      std::pair{std::string_view("non-ascii"), std::string("key\xc3\xa9")},
  };
  for (const auto &[name, apiKey] : invalidKeys) {
    const auto path = temp.path() / ("save-" + std::string(name) + ".json");
    const auto result =
        ir::IrCredentialStore::replaceApiKey(path, "tachi", apiKey);
    expect(!result.succeeded,
           "credential save rejects " + std::string(name));
    expect(result.diagnostic ==
               "credential API key format or length is invalid",
           "credential save reports format or length without key material");
    expect(!std::filesystem::exists(path),
           "rejected credential save creates no file");
  }

  const std::array invalidJsonKeys = {
      std::pair{std::string_view("leading-space"), std::string(" leading")},
      std::pair{std::string_view("trailing-space"), std::string("trailing ")},
      std::pair{std::string_view("newline"), std::string("line\\nbreak")},
      std::pair{std::string_view("control"), std::string("key\\u0001value")},
      std::pair{std::string_view("del"),
                std::string("key") + static_cast<char>(0x7f) + "value"},
      std::pair{std::string_view("non-ascii"), std::string("key\\u00e9")},
  };
  for (const auto &[name, encodedApiKey] : invalidJsonKeys) {
    const auto path = temp.path() / ("load-" + std::string(name) + ".json");
    writeFile(path,
              "{\"schemaVersion\":1,\"providers\":{\"tachi\":{\"apiKey\":\"" +
                  encodedApiKey + "\"}}}");
    const auto loaded = ir::IrCredentialStore::load(path);
    expect(loaded.status == ir::IrCredentialLoadStatus::Invalid,
           "credential load rejects " + std::string(name));
    expect(loaded.diagnostics.size() == 1 &&
               loaded.diagnostics.front() ==
                   "credential API key format or length is invalid",
           "credential load reports format or length without key material");
    expect(loaded.credentials.apiKeys.empty(),
           "invalid loaded credential exposes no keys");
  }
}

void testRefusedBackupCleanupFailsClosed() {
  TempDirectory temp;
  const auto path = temp.path() / "ir-credentials.json";
  const std::string oldSecret = "old-canonical-secret";
  const std::string backupSecret = "sentinel-secret-in-refused-backup";
  const std::string replacementSecret = "replacement-secret-must-be-redacted";
  expect(ir::IrCredentialStore::replaceApiKey(path, "tachi", oldSecret)
             .succeeded,
         "refused cleanup fixture saves initial credentials");
  const auto backup = std::filesystem::path(path.string() + ".bak");
  writeFile(backup, backupSecret);

  atomic_file::Operations operations = atomic_file::defaultOperations();
  const auto realRemove = operations.remove;
  operations.remove = [backup, realRemove](const auto &candidate) {
    if (candidate != backup) {
      realRemove(candidate);
    }
  };

  ir::IrCredentials replacement;
  replacement.apiKeys["tachi"] = replacementSecret;
  const auto failed =
      ir::IrCredentialStore::save(path, replacement, &operations);
  expect(!failed.succeeded, "refused credential backup cleanup fails closed");
  expect(!failed.diagnostic.empty(),
         "refused credential backup cleanup returns a diagnostic");
  expect(failed.diagnostic.find(replacementSecret) == std::string::npos &&
             failed.diagnostic.find(backupSecret) == std::string::npos,
         "refused cleanup diagnostic excludes credential material");
  const auto loaded = ir::IrCredentialStore::load(path);
  expect(loaded.status == ir::IrCredentialLoadStatus::Loaded &&
             loaded.credentials.apiKeys.at("tachi") == oldSecret,
         "refused backup cleanup preserves canonical credentials");
}

void testAtomicFailureRollsBackPriorCredentials() {
  TempDirectory temp;
  const auto path = temp.path() / "ir-credentials.json";
  expect(ir::IrCredentialStore::replaceApiKey(path, "tachi", "old-key")
             .succeeded,
         "rollback fixture saves initial credentials");

  atomic_file::Operations operations = atomic_file::defaultOperations();
  const auto realReplace = operations.replace;
  operations.replace = [&](const auto &from, const auto &to,
                           std::string &error) {
    if (from == path.string() + ".tmp" && to == path) {
      error = "injected credential replacement failure";
      return false;
    }
    return realReplace(from, to, error);
  };

  ir::IrCredentials replacement;
  replacement.apiKeys["tachi"] = "new-secret-key";
  const auto failed =
      ir::IrCredentialStore::save(path, replacement, &operations);
  expect(!failed.succeeded, "injected credential write fails");
  expect(failed.diagnostic.find("new-secret-key") == std::string::npos,
         "atomic failure diagnostic excludes the replacement key");
  const auto loaded = ir::IrCredentialStore::load(path);
  expect(loaded.status == ir::IrCredentialLoadStatus::Loaded &&
             loaded.credentials.apiKeys.at("tachi") == "old-key",
         "atomic failure restores the prior credential file");
}

void testCredentialWritesUseOwnerOnlyPermissions() {
#ifndef _WIN32
  TempDirectory temp;
  const auto path = temp.path() / "ir-credentials.json";
  const mode_t previousUmask = ::umask(0022);
  const auto saved =
      ir::IrCredentialStore::replaceApiKey(path, "tachi", "private-key");
  ::umask(previousUmask);
  expect(saved.succeeded, "private credential fixture saves");

  std::error_code error;
  const auto permissions =
      std::filesystem::status(path, error).permissions() &
      std::filesystem::perms::mask;
  expect(!error &&
             permissions == (std::filesystem::perms::owner_read |
                             std::filesystem::perms::owner_write),
         "credential file is readable and writable only by its owner");

  expect(::chmod(path.c_str(), 0644) == 0,
         "loose credential fixture permissions are installed");
  expect(ir::IrCredentialStore::replaceApiKey(path, "tachi", "rotated-key")
             .succeeded,
         "credential rotation succeeds after tightening a legacy file");
  error.clear();
  const auto tightened =
      std::filesystem::status(path, error).permissions() &
      std::filesystem::perms::mask;
  expect(!error &&
             tightened == (std::filesystem::perms::owner_read |
                           std::filesystem::perms::owner_write),
         "credential rotation tightens an existing loose file");

  const auto alias = temp.path() / "alias.json";
  std::filesystem::create_hard_link(path, alias);
  expect(ir::IrCredentialStore::load(alias).status == ir::IrCredentialLoadStatus::Invalid,
         "credential loading refuses a second link to another profile's keys");
  expect(::chmod(alias.c_str(), 0644) == 0,
         "linked file has distinct test permissions");
  expect(!ir::IrCredentialStore::replaceApiKey(path, "tachi", "new-key").succeeded,
         "credential rotation refuses a multiply linked file");
  expect((std::filesystem::status(alias).permissions() &
          std::filesystem::perms::others_read) != std::filesystem::perms::none,
         "credential rotation leaves the unrelated link's permissions unchanged");
#endif
}

} // namespace

int main() {
  testMissingSaveLoadReplaceAndRemove();
  testMalformedFutureAndOversizedFilesFailClosed();
  testKeyAndProviderValidationDoesNotLeakSecrets();
  testMissingRemovalCleansLegacyCredentialArtifacts();
  testWhitespaceAndControlBytesAreRejectedOnSaveAndLoad();
  testRefusedBackupCleanupFailsClosed();
  testAtomicFailureRollsBackPriorCredentials();
  testCredentialWritesUseOwnerOnlyPermissions();
  if (failures != 0) {
    std::cerr << failures << " IR credential store test(s) failed\n";
    return 1;
  }
  std::cout << "IR credential store tests passed\n";
  return 0;
}
