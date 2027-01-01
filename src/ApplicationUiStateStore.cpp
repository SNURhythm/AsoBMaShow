#include "ApplicationUiStateStore.h"

#include "VersionedJson.h"
#include "i18n/Localization.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string_view>

namespace {
using nlohmann::json;

std::string_view modeName(MusicSelectToolbarMode mode) {
  switch (mode) {
  case MusicSelectToolbarMode::Expanded:
    return "expanded";
  case MusicSelectToolbarMode::Collapsed:
    return "collapsed";
  case MusicSelectToolbarMode::Hidden:
    return "hidden";
  }
  return "expanded";
}

bool decodeMode(const json &encoded, MusicSelectToolbarMode &mode) {
  if (!encoded.is_string()) {
    return false;
  }
  const auto value = encoded.get<std::string>();
  if (value == "expanded") {
    mode = MusicSelectToolbarMode::Expanded;
    return true;
  }
  if (value == "collapsed") {
    mode = MusicSelectToolbarMode::Collapsed;
    return true;
  }
  if (value == "hidden") {
    mode = MusicSelectToolbarMode::Hidden;
    return true;
  }
  return false;
}

ApplicationUiStateLoadStatus
mapStatus(versioned_json::LoadStatus status) {
  switch (status) {
  case versioned_json::LoadStatus::Loaded:
    return ApplicationUiStateLoadStatus::Loaded;
  case versioned_json::LoadStatus::Missing:
    return ApplicationUiStateLoadStatus::Missing;
  case versioned_json::LoadStatus::FutureVersion:
    return ApplicationUiStateLoadStatus::FutureVersion;
  case versioned_json::LoadStatus::IoError:
  case versioned_json::LoadStatus::Malformed:
  case versioned_json::LoadStatus::InvalidRoot:
  case versioned_json::LoadStatus::MigrationFailed:
    return ApplicationUiStateLoadStatus::Invalid;
  }
  return ApplicationUiStateLoadStatus::Invalid;
}
} // namespace

std::filesystem::path
applicationUiStatePath(const std::filesystem::path &applicationDataRoot) {
  return applicationDataRoot / "application-ui-state.json";
}

ApplicationUiStateLoadResult
ApplicationUiStateStore::Load(const std::filesystem::path &path) {
  static const std::array<versioned_json::Migration, 1> migrations = {
      [](json &, std::string &) { return true; }};
  auto loaded = versioned_json::loadAndMigrate(
      path, ApplicationUiState::kSchemaVersion, migrations);
  ApplicationUiStateLoadResult result{
      .status = mapStatus(loaded.status),
      .diagnostics = std::move(loaded.diagnostics),
  };
  if (loaded.status != versioned_json::LoadStatus::Loaded) {
    return result;
  }

  const auto reminders = loaded.document.find("reminders");
  if (reminders != loaded.document.end()) {
    if (reminders->is_object() && reminders->contains("daily") &&
        (*reminders)["daily"].is_boolean() && reminders->contains("comeback") &&
        (*reminders)["comeback"].is_boolean() && reminders->contains("hour") &&
        (*reminders)["hour"].is_number_integer() && (*reminders)["hour"] >= 0 &&
        (*reminders)["hour"] < 24 && reminders->contains("minute") &&
        (*reminders)["minute"].is_number_integer() && (*reminders)["minute"] >= 0 &&
        (*reminders)["minute"] < 60) {
      result.state.reminders = {(*reminders)["daily"].get<bool>(),
          (*reminders)["comeback"].get<bool>(), (*reminders)["hour"].get<int>(),
          (*reminders)["minute"].get<int>()};
    } else {
      result.diagnostics.emplace_back("Invalid reminders; notifications disabled");
    }
  }

  const auto language = loaded.document.find("language");
  if (language != loaded.document.end()) {
    if (language->is_string() &&
        i18n::isLanguagePreference(language->get<std::string>())) {
      result.state.language = language->get<std::string>();
    } else {
      result.diagnostics.emplace_back("Unsupported language; using system language");
    }
  }

  const auto defaults = loaded.document.find("defaultDifficultyTablesSeeded");
  if (defaults != loaded.document.end() && defaults->is_boolean()) {
    result.state.onlineDifficultyTablesRevision = defaults->get<bool>() ? 1 : 0;
  }
  // Revision 1 shipped the original defaults; revision 2 added the Aery pair.
  // Read old flags only for migration, and preserve revisions from newer builds.
  result.state.bundledDifficultyTablesRevision =
      result.state.onlineDifficultyTablesRevision;
  const auto aery = loaded.document.find("aeryDifficultyTablesSeeded");
  if (aery != loaded.document.end() && aery->is_boolean() && aery->get<bool>()) {
    result.state.bundledDifficultyTablesRevision = 2;
  }
  for (const auto &[key, value] : {
           std::pair{"bundledDifficultyTablesRevision",
                     &result.state.bundledDifficultyTablesRevision},
           std::pair{"onlineDifficultyTablesRevision",
                     &result.state.onlineDifficultyTablesRevision}}) {
    const auto revision = loaded.document.find(key);
    if (revision != loaded.document.end() && revision->is_number_integer() &&
        *revision >= 0 && *revision <= std::numeric_limits<int>::max()) {
      *value = std::max(*value, revision->get<int>());
    }
  }

  const auto toolbar = loaded.document.find("musicSelectToolbar");
  const auto tutorial = loaded.document.find("newcomerTutorialCompleted");
  if (tutorial != loaded.document.end()) {
    if (tutorial->is_boolean()) {
      result.state.newcomerTutorialCompleted = tutorial->get<bool>();
    } else {
      result.diagnostics.emplace_back("Invalid tutorial completion; offering tutorial");
    }
  }
  if (toolbar == loaded.document.end() || !toolbar->is_object()) {
    result.diagnostics.emplace_back(
        "musicSelectToolbar must be an object");
    return result;
  }
  const auto mode = toolbar->find("mode");
  auto &state = result.state.musicSelectToolbar;
  if (mode == toolbar->end() || !decodeMode(*mode, state.mode)) {
    result.diagnostics.emplace_back("Invalid toolbar mode");
  }
  const auto coordinate = [&](const char *key, float &target) {
    const auto value = toolbar->find(key);
    if (value == toolbar->end() || !value->is_number()) return false;
    const auto number = value->get<double>();
    if (!std::isfinite(number) ||
        std::abs(number) > std::numeric_limits<float>::max()) return false;
    target = static_cast<float>(number);
    return true;
  };
  const bool validX = coordinate("x", state.x);
  const bool validY = coordinate("y", state.y);
  const auto hasPosition = toolbar->find("hasPosition");
  if (validX && validY && hasPosition != toolbar->end() && hasPosition->is_boolean()) {
    state.hasPosition = hasPosition->get<bool>();
  } else {
    result.diagnostics.emplace_back("Invalid toolbar position");
  }
  return result;
}

bool ApplicationUiStateStore::SaveAtomic(const std::filesystem::path &path,
                                         const ApplicationUiState &state,
                                         std::string &diagnostic) {
  const auto previous = Load(path);
  if (previous.status == ApplicationUiStateLoadStatus::FutureVersion) {
    diagnostic = "application state was written by a newer version";
    return false;
  }
  if (!state.reminders.valid()) {
    diagnostic = "Invalid reminder time";
    return false;
  }
  const auto &toolbar = state.musicSelectToolbar;
  const json document = {
      {"schemaVersion", ApplicationUiState::kSchemaVersion},
      {"language", i18n::isLanguagePreference(state.language)
                       ? state.language : "system"},
      {"newcomerTutorialCompleted", state.newcomerTutorialCompleted},
      {"reminders", {{"daily", state.reminders.daily}, {"comeback", state.reminders.comeback},
                     {"hour", state.reminders.hour}, {"minute", state.reminders.minute}}},
      {"onlineDifficultyTablesRevision", state.onlineDifficultyTablesRevision},
      {"bundledDifficultyTablesRevision", state.bundledDifficultyTablesRevision},
      {"musicSelectToolbar",
       {{"mode", modeName(toolbar.mode)},
        {"x", toolbar.x},
        {"y", toolbar.y},
        {"hasPosition", toolbar.hasPosition}}},
  };
  if (previous.status == ApplicationUiStateLoadStatus::Loaded &&
      !previous.diagnostics.empty()) {
    const auto encoded = document.dump(2) + "\n";
    return atomic_file::writePreservingBackup(
        path, std::as_bytes(std::span(encoded)), diagnostic);
  }
  return versioned_json::saveAtomic(path, document, diagnostic);
}
