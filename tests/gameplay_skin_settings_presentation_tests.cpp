#include "scene/GameplaySkinSettingsPresentation.h"
#include "skin/beatoraja/BeatorajaSkinConfiguration.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

skin::SkinEntryId entryId(std::string suffix = {}) {
  return {.package = {.directoryName = "package" + suffix,
                      .collisionKey = "package-key" + suffix},
          .packageRelativePath = "play/7key" + suffix + ".lua",
          .collisionKey = "entry-key" + suffix};
}

skin::GameplaySkinEntryRow entryRow() {
  skin::GameplaySkinEntryRow row;
  row.entry = entryId();
  row.metadata.displayName = "Display";
  row.metadata.author = "Author";
  row.metadata.skinType = 0;
  row.metadata.authoredWidth = 1280;
  row.metadata.authoredHeight = 720;
  row.metadata.categories = {{.name = "Mode", .items = {"Normal", "Mirror"}}};
  row.metadata.options = {
      {.category = "Lane",
       .name = "Lane cover",
       .choices = {{.label = "Off", .value = 0}, {.label = "On", .value = 1}},
       .defaultLabel = "Off"}};
  row.metadata.files = {{.category = "Sound",
                         .name = "Judge sound",
                         .pattern = "*.wav",
                         .defaultValue = "default.wav",
                         .choices = {"default.wav", "quiet.wav"}}};
  row.metadata.offsets = {
      {.category = "Judge",
       .name = "Judge position",
       .id = 7,
       .permissions = skin::kOffsetPermissionX | skin::kOffsetPermissionY}};
  row.revisionDigest = "same-revision";
  row.configurationDigest = "same-configuration";
  row.validation = skin::SkinValidationDisposition::Selectable7Key;
  row.settings.options["Lane cover"] = 1;
  row.settings.filePaths["Judge sound"] = "quiet.wav";
  row.settings.offsets["Judge position"] = {
      .x = 1, .y = 2, .w = 3, .h = 4, .r = 5, .a = 6};
  row.settings.viewport = {.mode = skin::ViewportMode::Custom,
                           .customBase = skin::CustomViewportBase::Stretch,
                           .scaleX = 1.25F,
                           .scaleY = 0.75F,
                           .translateX = 17.0F,
                           .translateY = -9.0F};
  row.diagnostics = {
      {.code = "warning",
       .message = "Something changed",
       .virtualPath = "play/7key.lua",
       .severity = skin::DiagnosticSeverity::Warning,
       .source = skin::SkinSourceLocation{
           .virtualPath = "play/7key.lua", .line = 2, .column = 4}}};
  return row;
}

skin::GameplaySkinSettingsSnapshot snapshotWithEntry() {
  skin::GameplaySkinSettingsSnapshot snapshot;
  snapshot.state = skin::GameplaySkinSettingsState::Ready;
  snapshot.featureAvailable = true;
  snapshot.compatibilityEnabled = true;
  snapshot.selected7KeyEntry = entryId();
  snapshot.selectedSkinEntries.emplace(0, entryId());
  snapshot.entries = {entryRow()};
  snapshot.hasPackageProgress = true;
  snapshot.progress = {.phase = skin::SkinProgressPhase::Publishing,
                       .completedBytes = 10,
                       .totalBytes = 20,
                       .completedFiles = 3};
  snapshot.statusMessage = "Ready";
  return snapshot;
}

template <typename Mutation>
void requirePresentationChange(const skin::GameplaySkinSettingsSnapshot &base,
                               Mutation mutation, const char *message) {
  auto changed = base;
  mutation(changed);
  require(skin::gameplaySkinSettingsPresentationKey(base) !=
              skin::gameplaySkinSettingsPresentationKey(changed),
          message);
}

void testPreparedImportAvailabilityIsExact() {
  skin::GameplaySkinSettingsSnapshot snapshot;
  snapshot.state = skin::GameplaySkinSettingsState::Ready;
  snapshot.preparedName = skin::SkinPackageNameSuggestion{
      .originalSourceName = "source", .suggestedPackageName = "skin"};

  auto availability = skin::gameplaySkinSettingsActionAvailability(snapshot);
  require(!availability.ordinaryActions,
          "ordinary actions stay disabled during collision confirmation");
  require(!availability.canEditPreparedName,
          "automatic installs never expose a package-name edit gate");
  require(availability.canInstallPrepared,
          "a collision confirmation permits replacement");

  snapshot.preparedName->validationError = "invalid";
  availability = skin::gameplaySkinSettingsActionAvailability(snapshot);
  require(!availability.canEditPreparedName,
          "an invalid stale suggestion never exposes name editing");
  require(!availability.canInstallPrepared,
          "invalid NameReady cannot be installed");

  snapshot.state = skin::GameplaySkinSettingsState::Busy;
  snapshot.preparedName->validationError.clear();
  availability = skin::gameplaySkinSettingsActionAvailability(snapshot);
  require(!availability.canEditPreparedName && !availability.canInstallPrepared,
          "Busy never exposes collision confirmation actions");

  snapshot.state = skin::GameplaySkinSettingsState::Ready;
  snapshot.preparedName.reset();
  availability = skin::gameplaySkinSettingsActionAvailability(snapshot);
  require(availability.ordinaryActions && !availability.canEditPreparedName &&
              !availability.canInstallPrepared,
          "idle Ready with stale name data is not a collision confirmation");

  snapshot.preparedName = skin::SkinPackageNameSuggestion{
      .originalSourceName = "source", .suggestedPackageName = "skin"};
  snapshot.preparedName->validationError = "invalid";
  availability = skin::gameplaySkinSettingsActionAvailability(snapshot);
  require(!availability.ordinaryActions && !availability.canEditPreparedName &&
              !availability.canInstallPrepared,
          "an invalid prepared import does not expose ordinary actions");

  snapshot.state = skin::GameplaySkinSettingsState::Error;
  snapshot.preparedName = skin::SkinPackageNameSuggestion{
      .originalSourceName = "stale", .suggestedPackageName = "stale"};
  availability = skin::gameplaySkinSettingsActionAvailability(snapshot);
  require(availability.ordinaryActions && !availability.canEditPreparedName &&
              !availability.canInstallPrepared,
          "terminal Error is not a collision confirmation even when stale "
          "name data exists");
}

void testMetadataChangesInvalidateAnUnchangedDigest() {
  const auto base = snapshotWithEntry();
  requirePresentationChange(
      base,
      [](auto &value) { value.entries[0].metadata.displayName = "Other"; },
      "display-name changes invalidate presentation");
  requirePresentationChange(
      base, [](auto &value) { value.entries[0].metadata.author = "Other"; },
      "author changes invalidate presentation");
  requirePresentationChange(
      base, [](auto &value) { value.entries[0].metadata.authoredWidth = 1920; },
      "authored dimensions invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.entries[0].metadata.options[0].choices[0].label = "Disabled";
      },
      "option labels invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.entries[0].metadata.files[0].choices[0] = "replacement.wav";
      },
      "file choices invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.entries[0].metadata.offsets[0].permissions |=
            skin::kOffsetPermissionW;
      },
      "offset permissions invalidate presentation");
}

void testActionDrivingChangesInvalidatePresentation() {
  const auto base = snapshotWithEntry();
  requirePresentationChange(
      base, [](auto &value) { value.hasPackageProgress = false; },
      "package-progress visibility changes invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.rescanProgress.phase =
            skin::SkinRescanProgressPhase::ScanningVisiblePackages;
      },
      "rescan lifecycle phase changes invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.collisionPackage = skin::SkinPackageId{
            .directoryName = "collision", .collisionKey = "collision-key"};
      },
      "collision changes invalidate presentation");
  requirePresentationChange(
      base, [](auto &value) { value.featureAvailable = false; },
      "feature availability changes invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.safetyLevel = skin::SkinSafetyLevel::BeatorajaCompatibility;
      },
      "skin safety-level changes invalidate presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.pendingSafetyLevel = skin::SkinSafetyLevel::Unrestricted;
      },
      "pending unrestricted confirmation invalidates presentation");
  requirePresentationChange(
      base,
      [](auto &value) {
        value.selectedSkinEntries.emplace(1, entryId("-5k"));
      },
      "trait-specific selection changes invalidate presentation");
}

void testLayoutKeyIgnoresLiveOperationAndConfigurationValues() {
  const auto base = snapshotWithEntry();
  auto liveOperation = base;
  liveOperation.state = skin::GameplaySkinSettingsState::Busy;
  liveOperation.hasPackageProgress = false;
  liveOperation.statusMessage = "Saving skin configuration";
  liveOperation.progress.completedBytes = 19;
  liveOperation.progress.completedFiles = 4;
  liveOperation.rescanProgress.packageProgress.completedBytes = 11;
  require(skin::gameplaySkinSettingsLayoutKey(base) ==
              skin::gameplaySkinSettingsLayoutKey(liveOperation),
          "live operation progress does not rebuild the gameplay skins tab");

  auto configured = base;
  configured.entries[0].configurationDigest = "new-configuration";
  configured.entries[0].settings.options["Lane cover"] = 0;
  require(skin::gameplaySkinSettingsLayoutKey(base) ==
              skin::gameplaySkinSettingsLayoutKey(configured),
          "committed option values do not rebuild the gameplay skins tab");

  auto changedSelection = base;
  changedSelection.selectedSkinEntries.emplace(1, entryId("-5k"));
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(changedSelection),
          "trait selection changes rebuild the gameplay skins tab");

  auto changedCatalog = base;
  changedCatalog.entries[0].validation = skin::SkinValidationDisposition::Invalid;
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(changedCatalog),
          "catalog structure changes rebuild the gameplay skins tab");

  auto addedControl = base;
  addedControl.entries[0].metadata.options.push_back(
      {.category = "Appearance",
       .name = "Lane frame",
       .choices = {{.label = "Default", .value = 0},
                   {.label = "Minimal", .value = 1}},
       .defaultLabel = "Default"});
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(addedControl),
          "a skin with more controls rebuilds the gameplay skins tab");

  auto removedControl = base;
  removedControl.entries[0].metadata.offsets.clear();
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(removedControl),
          "a skin with fewer controls rebuilds the gameplay skins tab");

  auto failed = base;
  failed.state = skin::GameplaySkinSettingsState::Error;
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(failed),
          "terminal operation errors rebuild the gameplay skins tab");

  auto newDiagnostics = base;
  newDiagnostics.entries[0].diagnostics[0].message = "A new validation error";
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(newDiagnostics),
          "entry diagnostics rebuild the gameplay skins tab");

  auto newHistory = base;
  skin::SkinDiagnosticHistoryRecord record;
  record.recordSerial = 1;
  record.entry = entryId("-history");
  record.diagnostic.message = "New diagnostic history item";
  newHistory.history.push_back(std::move(record));
  require(skin::gameplaySkinSettingsLayoutKey(base) !=
              skin::gameplaySkinSettingsLayoutKey(newHistory),
          "diagnostic history changes rebuild the gameplay skins tab");
}

void testCommittedViewportChangesRefreshSettingsControls() {
  const auto base = snapshotWithEntry();
  const auto key = skin::gameplaySkinSettingsLayoutKey(base);
  const auto expectRefresh = [&](auto changeViewport, const char *message) {
    auto changed = base;
    changeViewport(changed.entries.front().settings.viewport);
    require(skin::gameplaySkinSettingsLayoutKey(changed) != key, message);
  };
  expectRefresh([](auto &viewport) { viewport.centerPlayArea = true; },
                "committed framing changes refresh selection and enable zoom controls");
  expectRefresh([](auto &viewport) { viewport.keepHudFixed = true; },
                "committed HUD framing changes refresh the selected framing button");
  expectRefresh([](auto &viewport) { viewport.playAreaZoom = 1.1F; },
                "committed zoom changes refresh the displayed percentage");
  expectRefresh([](auto &viewport) { viewport.playAreaBottomPaddingPercent = 1.0F; },
                "committed bottom padding changes refresh the displayed percentage");
  expectRefresh([](auto &viewport) { viewport = {}; },
                "resetting the viewport refreshes the displayed controls");
}

void testConfigurationInputSanitization() {
  require(skin::gameplaySkinSanitizedOffsetComponent("-12", 3) == -12,
          "valid skin offset input is preserved");
  require(skin::gameplaySkinSanitizedOffsetComponent("invalid", 3) == 3,
          "invalid skin offset input restores the committed value");
  require(skin::gameplaySkinSanitizedViewportComponent("1.25", 1.0F, 0.5F,
                                                        2.0F) == 1.25F,
          "valid skin viewport input is preserved");
  require(skin::gameplaySkinSanitizedViewportComponent("9", 1.0F, 0.5F,
                                                        2.0F) == 2.0F,
          "out-of-range skin viewport input is clamped before display");
  require(skin::gameplaySkinSanitizedViewportComponent("invalid", 1.0F,
                                                        0.5F, 2.0F) == 1.0F,
          "invalid skin viewport input restores the committed value");
}

void testPresentationEncodingHasNoDelimiterOrOptionalAmbiguity() {
  auto left = snapshotWithEntry();
  left.preparedName =
      skin::SkinPackageNameSuggestion{.originalSourceName = "source",
                                      .suggestedPackageName = "a:b",
                                      .validationError = "c"};
  auto right = left;
  right.preparedName->suggestedPackageName = "a";
  right.preparedName->validationError = "b:c";
  require(skin::gameplaySkinSettingsPresentationKey(left) !=
              skin::gameplaySkinSettingsPresentationKey(right),
          "length-prefixed strings cannot shift delimiters between fields");

  skin::SkinDiagnosticHistoryRecord record;
  record.recordSerial = 1;
  record.entry = entryId("-history");
  record.revisionDigest = "revision";
  record.configurationDigest = "configuration";
  record.diagnostic = {.code = "code", .message = "message"};
  left.history = {record};
  left.history[0].luaLine = 7;
  left.history[0].frameSerial.reset();
  right = left;
  right.history[0].luaLine.reset();
  right.history[0].frameSerial = 7;
  require(skin::gameplaySkinSettingsPresentationKey(left) !=
              skin::gameplaySkinSettingsPresentationKey(right),
          "optional history fields encode presence and identity");
}

void testCachedControllerPresentationKeyAvoidsReencodingStaticCatalogRows() {
  auto snapshot = snapshotWithEntry();
  snapshot.cachedPresentationKey = "catalog:12;profile:9;state:ready";
  require(skin::gameplaySkinSettingsPresentationKey(snapshot) ==
              snapshot.cachedPresentationKey,
          "controller-projected settings reuse their cached catalog key");
  snapshot.entries.resize(500, snapshot.entries.front());
  auto key = skin::gameplaySkinSettingsLayoutKey(snapshot);
  require(key.size() < 512, "controller layout keys exclude static skin metadata");
  snapshot.progress.completedFiles = 40;
  snapshot.cachedPresentationKey += ";progress:40";
  require(skin::gameplaySkinSettingsLayoutKey(snapshot) == key,
          "progress updates do not rebuild cached layouts");
  ++snapshot.layoutGeneration;
  require(skin::gameplaySkinSettingsLayoutKey(snapshot) != key,
          "a projection change refreshes the compact layout key");
  key = skin::gameplaySkinSettingsLayoutKey(snapshot);
  snapshot.history.push_back({.recordSerial = 22});
  require(skin::gameplaySkinSettingsLayoutKey(snapshot) != key,
          "history changes refresh cached layouts independently");
}

void testCatalogItemsFollowBeatorajaCategoryAndOtherOrder() {
  skin::SkinEntryMetadataSnapshot metadata;
  metadata.categories = {
      {.name = "Gameplay", .items = {"lane", "judge"}},
      {.name = "Appearance", .items = {"appearance"}},
  };
  metadata.options = {
      {.category = "lane", .name = "Lane position"},
      {.category = "", .name = "---------PLAY OPTION---------"},
      {.category = "appearance", .name = "Frame"},
  };
  metadata.files = {
      {.category = "judge", .name = "Judge font"},
      {.category = "", .name = "Loose file"},
  };
  metadata.offsets = {
      {.category = "lane", .name = "Lane offset"},
      {.category = "appearance", .name = "Frame offset"},
      {.category = "", .name = "Loose offset"},
  };

  const auto items = skin::gameplaySkinSettingsCatalogItems(metadata);
  const std::vector<skin::GameplaySkinCatalogItem> expected = {
      {.kind = skin::GameplaySkinCatalogItemKind::CategoryHeading,
       .label = "Gameplay"},
      {.kind = skin::GameplaySkinCatalogItemKind::Offset,
       .declarationIndex = 0},
      {.kind = skin::GameplaySkinCatalogItemKind::File,
       .declarationIndex = 0},
      {.kind = skin::GameplaySkinCatalogItemKind::Separator},
      {.kind = skin::GameplaySkinCatalogItemKind::CategoryHeading,
       .label = "Appearance"},
      {.kind = skin::GameplaySkinCatalogItemKind::Offset,
       .declarationIndex = 1},
      {.kind = skin::GameplaySkinCatalogItemKind::Separator},
      {.kind = skin::GameplaySkinCatalogItemKind::CategoryHeading,
       .label = "Other"},
      {.kind = skin::GameplaySkinCatalogItemKind::Option,
       .declarationIndex = 0},
      {.kind = skin::GameplaySkinCatalogItemKind::Option,
       .declarationIndex = 1},
      {.kind = skin::GameplaySkinCatalogItemKind::Option,
       .declarationIndex = 2},
      {.kind = skin::GameplaySkinCatalogItemKind::File,
       .declarationIndex = 1},
      {.kind = skin::GameplaySkinCatalogItemKind::Offset,
       .declarationIndex = 2},
  };
  require(items.size() == expected.size(),
          "catalog projection has the pinned Beatoraja item count");
  if (items.size() != expected.size()) {
    return;
  }
  for (std::size_t index = 0; index < expected.size(); ++index) {
    require(items[index].kind == expected[index].kind &&
                items[index].declarationIndex == expected[index].declarationIndex &&
                items[index].label == expected[index].label,
            "catalog projection preserves Beatoraja category and Other order");
  }
}

void testStoredFileChoiceProjection() {
  const skin::SkinCatalogFileDeclaration file{
      .name = "Art", .defaultValue = "red",
      .choices = {"blue.bmp", "blue.png", "red.bmp", "Random"}};
  skin::EntryProfileSettings settings;
  require(skin::gameplaySkinFileSelection(file, settings).index == 2,
          "a unique extensionless file default points to its actual filename");
  for (const auto *raw : {"blue", "missing.bmp"}) {
    settings.filePaths["Art"] = raw;
    const auto selected = skin::gameplaySkinFileSelection(file, settings);
    require(selected.index == file.choices.size() && selected.unavailable == raw,
            "ambiguous and unavailable saved file names remain visible");
  }
  settings.filePaths["Art"] = "blue.png";
  require(skin::gameplaySkinFileSelection(file, settings).index == 1,
          "a complete file name takes precedence over stem matching");
}

void testMusicSelectChoicesExposeOnlyLuaEntries() {
  const auto trait = skin::skinTargetTraitForType(5);
  require(trait.has_value(), "music-select target exists for choice filtering");
  if (!trait) {
    return;
  }
  auto lua = entryRow();
  lua.metadata.skinType = 5;
  lua.entry.packageRelativePath = "select/main.luaskin";
  auto json = lua;
  json.entry.packageRelativePath = "select/select.json";
  auto lr2 = lua;
  lr2.entry.packageRelativePath = "select/select.lr2skin";

  require(skin::gameplaySkinEntrySelectableForTarget(lua, *trait),
          "type-5 Lua entry is exposed in Music Select choices");
  require(!skin::gameplaySkinEntrySelectableForTarget(json, *trait) &&
              !skin::gameplaySkinEntrySelectableForTarget(lr2, *trait),
          "type-5 JSON and LR2 entries stay installed but are not exposed");
}

void testDecideChoicesAreIndependentOfSixKeyGameplay() {
  const auto decide = skin::skinTargetTraitForType(6);
  const auto sixKey = skin::gameplaySkinTargetForKeyMode(6);
  require(decide && decide->kind == skin::SkinTargetKind::Decide &&
              decide->keyMode == 0 && sixKey && sixKey->skinType == -6,
          "Decide is a screen target independent of the 6K mode");
  auto row = entryRow();
  require(!skin::gameplaySkinEntrySelectableForTarget(row, *decide),
          "gameplay entries are excluded from Decide");
  row.metadata.skinType = 6;
  for (const auto *path : {"decide.luaskin", "decide.json", "decide.lr2skin"}) {
    row.entry.packageRelativePath = path;
    require(skin::gameplaySkinEntrySelectableForTarget(row, *decide) &&
                !skin::gameplaySkinEntrySelectableForTarget(row, *sixKey),
            "validated Decide entries are selectable only for their screen");
  }
}

void testNonSelectableEntriesRemainInManagementProjection() {
  auto snapshot = snapshotWithEntry();
  require(skin::gameplaySkinManagementEntries(snapshot).size() == 1,
          "a selected package with a single working skin remains manageable");
  snapshot.selectedSkinEntries.clear();
  snapshot.selected7KeyEntry.reset();
  auto second = entryRow();
  second.entry.packageRelativePath = "play/other.luaskin";
  second.entry.collisionKey = "entry-key-second";
  snapshot.entries.push_back(second);
  require(skin::gameplaySkinManagementEntries(snapshot).size() == 1,
          "a deselected normal package has one removal action for all its entries");
  auto invalid = entryRow();
  invalid.entry = entryId("-invalid");
  invalid.validation = skin::SkinValidationDisposition::Invalid;
  auto unavailable = entryRow();
  unavailable.entry = entryId("-unavailable");
  unavailable.validation = skin::SkinValidationDisposition::UnavailableType;
  snapshot.entries.push_back(std::move(invalid));
  snapshot.entries.push_back(std::move(unavailable));
  auto mixed = entryRow();
  mixed.entry = entryId("-broken");
  mixed.entry.package = entryId().package;
  mixed.validation = skin::SkinValidationDisposition::Invalid;
  snapshot.entries.push_back(std::move(mixed));

  const auto management = skin::gameplaySkinManagementEntries(snapshot);
  require(management.size() == 3 && management[0].package == entryId().package &&
              management[0].unavailable.size() == 1 &&
              management[0].unavailable.front() == &snapshot.entries.back() &&
              management[1].package == entryId("-invalid").package &&
              management[2].package == entryId("-unavailable").package,
          "mixed, invalid and unavailable packages retain their diagnostics and catalog order");
}

void testSkinPackageProgressUsesMeasuredWork() {
  require(skin::gameplaySkinPackageProgressDisplayText(
              {.phase = skin::SkinProgressPhase::Copying,
               .completedBytes = 1'536}) == "Copying skin files — 1.5 KB",
          "provider copies show measured bytes before a total or first completed file exists");
  require(
      skin::gameplaySkinPackageProgressDisplayText(
          {.phase = skin::SkinProgressPhase::Copying,
           .completedBytes = 1'536,
           .totalBytes = 3'072,
           .completedFiles = 7}) ==
          "Copying skin files — 50% (1.5 KB / 3.0 KB) • 7 files",
      "copy progress presents the operation service's measured byte and file work");
  require(skin::gameplaySkinPackageProgressDisplayText(
              {.phase = skin::SkinProgressPhase::Validating,
               .completedFiles = 3}) == "Validating skin • 3 files",
          "non-byte validation progress remains meaningful to the user");
}

void testSkinRescanProgressAvoidsInventedWorkTotals() {
  require(skin::gameplaySkinRescanProgressDisplayText(
              {.phase = skin::SkinRescanProgressPhase::LoadingProfileInventory}) ==
              "Loading skin profile inventory",
          "profile inventory has a concrete rescan status without fake totals");
  require(skin::gameplaySkinRescanProgressDisplayText(
              {.phase = skin::SkinRescanProgressPhase::ScanningVisiblePackages,
               .packageProgress = {.phase = skin::SkinProgressPhase::Copying,
                                   .completedBytes = 1,
                                   .totalBytes = 2,
                                   .completedFiles = 1}}) ==
              "Copying skin files — 50% (1 B / 2 B) • 1 file",
          "package scan delegates to measured package-worker progress");
}

void testSettingsTargetsIncludeCompatibleModesInNumericOrder() {
  const auto targets = skin::gameplaySkinSettingsTargets();
  const std::vector<std::string_view> expected = {
      "4K", "5K", "5K1S", "5K DP", "6K", "7K", "7K1S", "7K DP", "8K", "9K",
      "24K", "24K Double", "Music Select", "Decide", "Result", "Course Result"};
  require(targets.size() == expected.size(), "all gameplay modes and screen targets are visible");
  for (std::size_t i = 0; i < targets.size(); ++i) {
    require(targets[i].label == expected[i], "key labels sort numerically with DP beside single play");
    if (targets[i].skinType < 0) {
      require(targets[i].skinType < 0, "additional tabs keep separate settings identities");
      auto row = entryRow();
      row.metadata.skinType = targets[i].keyMode <= 5 ? 1 : 0;
      require(skin::gameplaySkinEntrySelectableForTarget(row, targets[i]),
              "additional modes offer their compatible custom skins");
    }
  }
}

void testPreviewSettingsResolveTheSelectedModeCatalog() {
  auto snapshot = snapshotWithEntry();
  const auto *original = &snapshot.entries.front();
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, 7) == original,
          "7K1S preview uses the selected 7K1S catalog");
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, -7) == nullptr,
          "scratchless built-in preview does not borrow the original catalog");
  snapshot.follow7K1S = true;
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, -7) == original,
          "follow-original preview exposes its effective skin's catalog");
  snapshot.follow7K1S = false;
  snapshot.selectedSkinEntries[-7] = original->entry;
  snapshot.selectedSkinEntries[-6] = original->entry;
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, -7) == original &&
              skin::gameplaySkinSettingsEntryForKeyMode(snapshot, 6) == original,
          "explicit scratchless and compatible-mode selections resolve their own target");
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, 14) == nullptr,
          "DP preview does not edit another mode's selected skin");
  snapshot.compatibilityEnabled = false;
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, 7) == nullptr,
          "disabled skins show built-in preview settings");
  snapshot.compatibilityEnabled = true;
  snapshot.entries.front().validation = skin::SkinValidationDisposition::Invalid;
  require(skin::gameplaySkinSettingsEntryForKeyMode(snapshot, 7) == nullptr,
          "invalid selections do not expose an unrelated settings catalog");
}

void testPreviewReloadKeyTracksCommittedSkinSettingsOnly() {
  const auto snapshot = snapshotWithEntry();
  const auto key = skin::gameplaySkinPreviewConfigurationKey(snapshot, 7);
  auto changed = snapshot;
  changed.state = skin::GameplaySkinSettingsState::Busy;
  changed.statusMessage = "Validating";
  changed.progress.completedBytes++;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) == key,
          "validation progress does not restart the active preview");
  require(!skin::gameplaySkinPreviewCanReload(changed, true),
          "a pending profile commit cannot replace the active preview");
  require(!skin::gameplaySkinPreviewCanReload(snapshot, false),
          "preview waits for activation revalidation after persistence");
  require(skin::gameplaySkinPreviewCanReload(snapshot, true),
          "ready committed configuration can replace the preview");
  changed.entries.front().configurationDigest = "new-option-file-or-offset";
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key,
          "committed catalog settings reload the preview");
  changed = snapshot;
  changed.entries.front().settings.viewport.translateX += 10;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key,
          "viewport edits reload even though the skin configuration digest excludes viewport");
  changed = snapshot;
  changed.entries.front().settings.viewport.centerPlayArea = true;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key,
          "play area framing updates the live preview");
  const auto focusedKey = skin::gameplaySkinPreviewConfigurationKey(changed, 7);
  changed.entries.front().settings.viewport.keepHudFixed = true;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != focusedKey,
          "HUD framing changes update the live preview");
  changed.entries.front().settings.viewport.playAreaZoom = 1.5F;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != focusedKey,
          "play area zoom updates the live preview");
  changed = snapshot;
  changed.entries.front().settings.viewport.playAreaBottomPaddingPercent = 12.5F;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key,
          "bottom padding updates the live preview even though the skin digest excludes viewport");
  changed = snapshot;
  changed.entries.front().settings.fastSlowCriteria =
      player_settings::JudgementTimingDisplayCriteria::Off;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key &&
              skin::gameplaySkinSettingsLayoutKey(changed) !=
                  skin::gameplaySkinSettingsLayoutKey(snapshot),
          "FAST/SLOW criteria edits refresh the editor and live preview");
  changed = snapshot;
  changed.entries.front().settings.millisecondsCriteria =
      player_settings::JudgementTimingDisplayCriteria::GoodOrBelow;
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key &&
              skin::gameplaySkinSettingsLayoutKey(changed) !=
                  skin::gameplaySkinSettingsLayoutKey(snapshot),
          "millisecond criteria refresh both the editor and live preview");
  changed = snapshot;
  changed.entries.front().revisionDigest = "new-revision";
  require(skin::gameplaySkinPreviewConfigurationKey(changed, 7) != key,
          "skin revalidation reloads a changed installed revision");
  changed = snapshot;
  changed.follow7K1S = true;
  require(skin::gameplaySkinSettingsTargetForKeyMode(changed, -7)->skinType == 0,
          "follow-original edits target the same profile settings as the preview skin");
  changed.follow7K1S = false;
  require(skin::gameplaySkinSettingsTargetForKeyMode(changed, -7)->skinType == -7,
          "independent scratchless settings keep their separate configuration target");
}

void testGameplaySkinTraitsRuntimeAvailabilityRequiresBothServices() {
  require(!skin::gameplaySkinTraitsRuntimeAvailable(false, false),
          "compiled-out skins do not own the traits panel");
  require(!skin::gameplaySkinTraitsRuntimeAvailable(true, false),
          "an unavailable skin controller leaves built-in controls in their "
          "normal settings tabs");
  require(skin::gameplaySkinTraitsRuntimeAvailable(true, true),
          "ready skin services move built-in controls into gameplay traits");
}

void testViewportModeChangesPreserveEveryOtherField() {
  const skin::ViewportSettings original = {
      .mode = skin::ViewportMode::Custom,
      .customBase = skin::CustomViewportBase::Stretch,
      .scaleX = 1.5F,
      .scaleY = 0.625F,
      .translateX = 23.0F,
      .translateY = -31.0F,
      .centerPlayArea = true,
      .keepHudFixed = true,
      .playAreaZoom = 1.4F,
      .playAreaBottomPaddingPercent = 12.5F,
  };

  for (const auto mode : {skin::ViewportMode::Fit, skin::ViewportMode::Stretch,
                          skin::ViewportMode::Custom}) {
    auto expected = original;
    expected.mode = mode;
    require(skin::gameplaySkinViewportWithMode(original, mode) == expected,
            "mode switch preserves customBase and every numeric field");
  }

  auto expected = original;
  expected.mode = skin::ViewportMode::Custom;
  expected.customBase = skin::CustomViewportBase::Fit;
  require(skin::gameplaySkinViewportWithCustomBase(
              original, skin::CustomViewportBase::Fit) == expected,
          "custom-base switch preserves all numeric fields");
}

void testPreviewSkinChoicesRespectModeAndFollowSelection() {
  auto snapshot = snapshotWithEntry();
  auto incompatible = entryRow();
  incompatible.entry = entryId("-dp");
  incompatible.metadata.skinType = 2;
  auto invalid = entryRow();
  invalid.entry = entryId("-invalid");
  invalid.validation = skin::SkinValidationDisposition::Invalid;
  snapshot.entries.push_back(incompatible);
  snapshot.entries.push_back(invalid);
  snapshot.follow7K1S = true;
  const auto target = *skin::gameplaySkinTargetForKeyMode(-7);
  auto selection = skin::gameplaySkinSelectionForTarget(snapshot, target);
  require(selection.entries.size() == 1 && selection.selectedRow == &snapshot.entries[0] &&
              selection.followsOriginal && selection.hasSelectedEntry,
          "scratchless preview offers compatible valid skins and shows its followed selection");
  snapshot.follow7K1S = false;
  selection = skin::gameplaySkinSelectionForTarget(snapshot, target);
  require(!selection.followsOriginal && !selection.hasSelectedEntry && !selection.selectedRow,
          "independent scratchless Built-in does not inherit the original skin selection");
  snapshot.selectedSkinEntries[-7] = entryId();
  selection = skin::gameplaySkinSelectionForTarget(snapshot, target);
  require(selection.selectedRow == &snapshot.entries[0],
          "an explicit scratchless selection resolves to the installed skin");
  snapshot.selectedSkinEntries[-7] = entryId("-missing");
  selection = skin::gameplaySkinSelectionForTarget(snapshot, target);
  require(selection.hasSelectedEntry && !selection.selectedRow,
          "a missing selection remains distinguishable from Built-in");
}

} // namespace

int main() {
  {
    skin::GameplaySkinOperationModalState modal;
    skin::GameplaySkinSettingsSnapshot snapshot;
    snapshot.state = skin::GameplaySkinSettingsState::Busy;
    modal.update(snapshot);
    require(modal.visible && modal.busy, "installation shows the progress modal");
    modal.dismiss();
    require(modal.visible, "Close cannot dismiss active installation work");
    snapshot.state = skin::GameplaySkinSettingsState::Error;
    snapshot.statusMessage = "Invalid skin archive";
    modal.update(snapshot);
    require(modal.visible && !modal.busy && modal.error == snapshot.statusMessage,
            "installation failure stays in the same modal with its diagnostic");
    modal.dismiss();
    modal.update(snapshot);
    require(!modal.visible, "polling and view rebuilds do not reopen dismissed errors");
    modal.action({.accepted = true});
    modal.update(snapshot);
    require(!modal.visible, "accepted revalidation does not reopen a previous failure");
    snapshot.state = skin::GameplaySkinSettingsState::Busy;
    modal.update(snapshot);
    snapshot.state = skin::GameplaySkinSettingsState::Error;
    modal.update(snapshot);
    require(modal.visible, "a retry can show the same error again");
    snapshot.state = skin::GameplaySkinSettingsState::Ready;
    snapshot.statusMessage = "Installed";
    modal.update(snapshot);
    require(!modal.visible && modal.error.empty(), "success closes the progress modal");
    modal.action({.accepted = false, .message = "Picker unavailable"});
    modal.update(snapshot);
    require(modal.visible && modal.error == "Picker unavailable",
            "immediate action failures also appear in the modal");
    modal.dismiss();
    modal.update(snapshot);
    require(!modal.visible, "immediate failures stay dismissed");
    modal.action({.accepted = false, .message = "Picker unavailable"});
    modal.update(snapshot);
    require(modal.visible, "repeated immediate failures can reopen the modal");
  }
  testPreviewSkinChoicesRespectModeAndFollowSelection();
  testPreparedImportAvailabilityIsExact();
  testMetadataChangesInvalidateAnUnchangedDigest();
  testActionDrivingChangesInvalidatePresentation();
  testLayoutKeyIgnoresLiveOperationAndConfigurationValues();
  testCommittedViewportChangesRefreshSettingsControls();
  testConfigurationInputSanitization();
  testPresentationEncodingHasNoDelimiterOrOptionalAmbiguity();
  testCachedControllerPresentationKeyAvoidsReencodingStaticCatalogRows();
  testCatalogItemsFollowBeatorajaCategoryAndOtherOrder();
  testStoredFileChoiceProjection();
  testMusicSelectChoicesExposeOnlyLuaEntries();
  testDecideChoicesAreIndependentOfSixKeyGameplay();
  testNonSelectableEntriesRemainInManagementProjection();
  testSkinPackageProgressUsesMeasuredWork();
  testSkinRescanProgressAvoidsInventedWorkTotals();
  testSettingsTargetsIncludeCompatibleModesInNumericOrder();
  testPreviewSettingsResolveTheSelectedModeCatalog();
  testPreviewReloadKeyTracksCommittedSkinSettingsOnly();
  testGameplaySkinTraitsRuntimeAvailabilityRequiresBothServices();
  testViewportModeChangesPreserveEveryOtherField();
  return 0;
}
