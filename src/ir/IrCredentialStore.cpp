#include "IrCredentialStore.h"

#include "../VersionedJson.h"
#include "IrProfileSettings.h"

#include "nlohmann/json.hpp"

#include <array>
#include <span>
#include <system_error>
#include <utility>

namespace ir {
namespace {

using nlohmann::json;
constexpr std::size_t kMaximumProviders = 64;

std::string redactKeys(std::string diagnostic,
                       const IrCredentials &credentials) {
  for (const auto &[providerId, key] : credentials.apiKeys) {
    (void)providerId;
    if (key.empty()) {
      continue;
    }
    std::size_t offset = 0;
    while ((offset = diagnostic.find(key, offset)) != std::string::npos) {
      diagnostic.replace(offset, key.size(), "[redacted]");
      offset += 10;
    }
  }
  return diagnostic;
}

IrCredentialWriteResult invalidWrite(std::string diagnostic) {
  return {.succeeded = false, .diagnostic = std::move(diagnostic)};
}

bool validateCredentials(const IrCredentials &credentials,
                         std::string &diagnostic) {
  if (credentials.apiKeys.size() > kMaximumProviders) {
    diagnostic = "credential provider count exceeds the supported limit";
    return false;
  }
  for (const auto &[providerId, apiKey] : credentials.apiKeys) {
    if (!ir::isValidProviderId(providerId)) {
      diagnostic = "credential provider ID is invalid";
      return false;
    }
    if (!IrCredentialStore::isApiKeyFormatValid(apiKey)) {
      diagnostic = "credential API key format or length is invalid";
      return false;
    }
  }
  return true;
}

json credentialsToJson(const IrCredentials &credentials) {
  json providers = json::object();
  for (const auto &[providerId, apiKey] : credentials.apiKeys) {
    providers[providerId] = {{"apiKey", apiKey}};
  }
  return {{"schemaVersion", IrCredentialStore::kCurrentSchemaVersion},
          {"providers", std::move(providers)}};
}

} // namespace

IrCredentialLoadResult
IrCredentialStore::load(const std::filesystem::path &path) {
  IrCredentialLoadResult result;
  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (error == std::errc::no_such_file_or_directory ||
      (!error && !std::filesystem::exists(status))) {
    result.status = IrCredentialLoadStatus::Missing;
    return result;
  }
  if (error || !std::filesystem::is_regular_file(status) ||
      std::filesystem::hard_link_count(path, error) != 1) {
    result.status = IrCredentialLoadStatus::Invalid;
    result.diagnostics.push_back("credentials require a regular file with a single link");
    return result;
  }
  const auto size = std::filesystem::file_size(path, error);
  if (error || size > kMaximumFileBytes) {
    result.status = IrCredentialLoadStatus::Invalid;
    result.diagnostics.push_back(error ? "credential file size is unavailable"
                                       : "credential file exceeds size limit");
    return result;
  }

  const std::array<versioned_json::Migration, 1> migrations = {
      [](json &document, std::string &) {
        if (!document.contains("providers")) {
          document["providers"] = json::object();
        }
        return true;
      }};
  auto loaded =
      versioned_json::loadAndMigrate(path, kCurrentSchemaVersion, migrations);
  if (loaded.status == versioned_json::LoadStatus::Missing) {
    result.status = IrCredentialLoadStatus::Missing;
    return result;
  }
  if (loaded.status == versioned_json::LoadStatus::FutureVersion) {
    result.status = IrCredentialLoadStatus::FutureVersion;
    result.diagnostics = std::move(loaded.diagnostics);
    return result;
  }
  if (loaded.status != versioned_json::LoadStatus::Loaded) {
    result.status = IrCredentialLoadStatus::Invalid;
    result.diagnostics = std::move(loaded.diagnostics);
    return result;
  }

  const auto providers = loaded.document.find("providers");
  if (providers == loaded.document.end() || !providers->is_object()) {
    result.status = IrCredentialLoadStatus::Invalid;
    result.diagnostics.push_back("credential providers must be an object");
    return result;
  }
  if (providers->size() > kMaximumProviders) {
    result.status = IrCredentialLoadStatus::Invalid;
    result.diagnostics.push_back(
        "credential provider count exceeds the supported limit");
    return result;
  }
  IrCredentials credentials;
  for (const auto &[providerId, provider] : providers->items()) {
    if (!ir::isValidProviderId(providerId) || !provider.is_object()) {
      result.status = IrCredentialLoadStatus::Invalid;
      result.diagnostics.push_back("credential provider entry is invalid");
      return result;
    }
    const auto apiKey = provider.find("apiKey");
    if (apiKey == provider.end() || !apiKey->is_string()) {
      result.status = IrCredentialLoadStatus::Invalid;
      result.diagnostics.push_back("credential API key must be a string");
      return result;
    }
    const std::string value = apiKey->get<std::string>();
    if (!IrCredentialStore::isApiKeyFormatValid(value)) {
      result.status = IrCredentialLoadStatus::Invalid;
      result.diagnostics.push_back(
          "credential API key format or length is invalid");
      return result;
    }
    credentials.apiKeys.emplace(providerId, value);
  }
  result.credentials = std::move(credentials);
  result.status = IrCredentialLoadStatus::Loaded;
  return result;
}

IrCredentialWriteResult IrCredentialStore::save(
    const std::filesystem::path &path, const IrCredentials &credentials,
    const atomic_file::Operations *operations) {
  std::string diagnostic;
  if (!validateCredentials(credentials, diagnostic)) {
    return invalidWrite(redactKeys(std::move(diagnostic), credentials));
  }
  const std::string encoded = credentialsToJson(credentials).dump(2) + "\n";
  if (encoded.size() > kMaximumFileBytes) {
    return invalidWrite("credential file exceeds size limit");
  }
  if (!atomic_file::restrictToOwnerOnly(path, diagnostic)) {
    return invalidWrite(redactKeys(std::move(diagnostic), credentials));
  }
  const atomic_file::Operations privateOperations =
      atomic_file::privateFileOperations();
  const atomic_file::Operations *writeOperations =
      operations == nullptr ? &privateOperations : operations;
  if (!atomic_file::writeWithoutBackup(
          path, std::as_bytes(std::span(encoded)), diagnostic, writeOperations)) {
    return invalidWrite(redactKeys(std::move(diagnostic), credentials));
  }
  return {.succeeded = true};
}

IrCredentialWriteResult IrCredentialStore::replaceApiKey(
    const std::filesystem::path &path, std::string providerId,
    std::string apiKey, const atomic_file::Operations *operations) {
  if (!ir::isValidProviderId(providerId)) {
    return invalidWrite("credential provider ID is invalid");
  }
  if (!IrCredentialStore::isApiKeyFormatValid(apiKey)) {
    return invalidWrite("credential API key format or length is invalid");
  }
  auto loaded = load(path);
  if (loaded.status != IrCredentialLoadStatus::Loaded &&
      loaded.status != IrCredentialLoadStatus::Missing) {
    return invalidWrite("credential file cannot be safely updated");
  }
  loaded.credentials.apiKeys[std::move(providerId)] = std::move(apiKey);
  return save(path, loaded.credentials, operations);
}

IrCredentialWriteResult IrCredentialStore::removeApiKey(
    const std::filesystem::path &path, std::string providerId,
    const atomic_file::Operations *operations) {
  if (!ir::isValidProviderId(providerId)) {
    return invalidWrite("credential provider ID is invalid");
  }
  auto loaded = load(path);
  if (loaded.status == IrCredentialLoadStatus::Missing) {
    std::string diagnostic;
    if (!atomic_file::removeBackupArtifacts(path, diagnostic, operations)) {
      return invalidWrite(std::move(diagnostic));
    }
    return {.succeeded = true};
  }
  if (loaded.status != IrCredentialLoadStatus::Loaded) {
    return invalidWrite("credential file cannot be safely updated");
  }
  loaded.credentials.apiKeys.erase(providerId);
  return save(path, loaded.credentials, operations);
}

} // namespace ir
