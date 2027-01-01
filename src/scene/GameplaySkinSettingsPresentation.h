#pragma once

#include "GameplaySkinSettingsController.h"
#include "../skin/SkinTargetTraits.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace skin {

// Retained separately from the view tree so rotation/rebuilds do not reopen a
// dismissed failure. Busy operations keep using the same progress dialog.
struct GameplaySkinOperationModalState {
  bool visible = false;
  bool busy = false;
  std::string error;

  void action(const ControllerActionResult &result);
  void update(const GameplaySkinSettingsSnapshot &snapshot);
  void dismiss();

private:
  i18n::Text actionError;
  std::string dismissedError;
};

// Negative skin types identify additional mode tabs, never catalog types.
[[nodiscard]] std::vector<SkinTargetTrait> gameplaySkinSettingsTargets();

struct GameplaySkinSettingsActionAvailability {
  bool ordinaryActions = false;
  bool canCancel = false;
  bool canEditPreparedName = false;
  bool canInstallPrepared = false;
};

struct GameplaySkinSelection {
  std::vector<const GameplaySkinEntryRow *> entries;
  const GameplaySkinEntryRow *selectedRow = nullptr;
  bool followsOriginal = false;
  bool hasSelectedEntry = false;
};

[[nodiscard]] GameplaySkinSelection gameplaySkinSelectionForTarget(
    const GameplaySkinSettingsSnapshot &snapshot, const SkinTargetTrait &target);

// The native settings screen consumes this projection in the same sequence as
// Beatoraja's SkinConfigurationView: declared category heading, its resolved
// items, a separator, then ungrouped declarations under Other.  Declaration
// indices address the corresponding metadata vectors.
enum class GameplaySkinCatalogItemKind {
  CategoryHeading,
  Separator,
  Option,
  File,
  Offset,
};

struct GameplaySkinCatalogItem {
  GameplaySkinCatalogItemKind kind = GameplaySkinCatalogItemKind::Separator;
  std::size_t declarationIndex = 0;
  std::string label;
};

[[nodiscard]] std::vector<GameplaySkinCatalogItem>
gameplaySkinSettingsCatalogItems(const SkinEntryMetadataSnapshot &metadata);

struct GameplaySkinFileSelection {
  std::size_t index = 0;
  std::string unavailable;
};

[[nodiscard]] GameplaySkinFileSelection gameplaySkinFileSelection(
    const SkinCatalogFileDeclaration &file, const EntryProfileSettings &settings);

[[nodiscard]] std::optional<SkinTargetTrait> gameplaySkinSettingsTargetForKeyMode(
    const GameplaySkinSettingsSnapshot &snapshot, int keyMode) noexcept;

// Changes only when the effective preview skin, its configuration, viewport,
// or safety policy changes; progress/status updates do not restart playback.
[[nodiscard]] std::string gameplaySkinPreviewConfigurationKey(
    const GameplaySkinSettingsSnapshot &snapshot, int keyMode);

[[nodiscard]] bool gameplaySkinPreviewCanReload(
    const GameplaySkinSettingsSnapshot &snapshot, bool presentationReady) noexcept;

// Resolve the preview's effective gameplay selection, including scratchless
// modes which follow their original skin. The returned row belongs to snapshot.
[[nodiscard]] const GameplaySkinEntryRow *gameplaySkinSettingsEntryForKeyMode(
    const GameplaySkinSettingsSnapshot &snapshot, int keyMode) noexcept;

// Removal applies to the package. Keep every failed entry visible within
// that one row, including in packages with other playable entries.
struct GameplaySkinManagementPackage {
  SkinPackageId package;
  std::vector<const GameplaySkinEntryRow *> unavailable;
};

[[nodiscard]] std::vector<GameplaySkinManagementPackage>
gameplaySkinManagementEntries(const GameplaySkinSettingsSnapshot &snapshot);

[[nodiscard]] bool gameplaySkinEntrySelectableForTarget(
    const GameplaySkinEntryRow &entry,
    const SkinTargetTrait &target) noexcept;

[[nodiscard]] GameplaySkinSettingsActionAvailability
gameplaySkinSettingsActionAvailability(
    const GameplaySkinSettingsSnapshot &snapshot) noexcept;

// The native Built-in trait panel replaces the legacy controls only when the
// Lua feature and its settings controller are both available. Otherwise the
// normal Timing, Visual, and Lane tabs retain those controls.
[[nodiscard]] bool gameplaySkinTraitsRuntimeAvailable(
    bool luaFeatureAvailable, bool controllerAvailable) noexcept;

// Returns a canonical, unambiguous encoding of every snapshot field that can
// affect the rendered settings tab or any action exposed by it.
[[nodiscard]] std::string gameplaySkinSettingsPresentationKey(
    const GameplaySkinSettingsSnapshot &snapshot);

// Returns the subset of snapshot state that changes the shape of the native
// settings tab. Live operation state and committed configuration values are
// updated without reconstructing the full view tree.
[[nodiscard]] std::string gameplaySkinSettingsLayoutKey(
    const GameplaySkinSettingsSnapshot &snapshot);

// Formats only progress emitted by the package worker. The picker and
// profile-inventory phases deliberately remain status text because they do
// not have measured byte/file totals.
[[nodiscard]] std::string
gameplaySkinPackageProgressDisplayText(const SkinProgress &progress);

[[nodiscard]] std::string
gameplaySkinRescanProgressDisplayText(const SkinRescanProgress &progress);

[[nodiscard]] ViewportSettings
gameplaySkinViewportWithMode(ViewportSettings current,
                             ViewportMode mode) noexcept;

[[nodiscard]] ViewportSettings
gameplaySkinViewportWithCustomBase(ViewportSettings current,
                                   CustomViewportBase customBase) noexcept;

// These values are written back into retained text inputs after an accepted
// edit, keeping the field aligned with the queued and persisted value.
[[nodiscard]] int gameplaySkinSanitizedOffsetComponent(
    std::string_view text, int fallback) noexcept;

[[nodiscard]] float gameplaySkinSanitizedViewportComponent(
    std::string_view text, float fallback, float minimum, float maximum);

} // namespace skin
