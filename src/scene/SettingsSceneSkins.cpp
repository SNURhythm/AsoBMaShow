#include "../GameplayKeyMode.h"
#include "../i18n/Localization.h"
#include "SettingsSceneShared.h"

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS

#include "GameplaySkinSettingsController.h"
#include "GameplaySkinSettingsPresentation.h"
#include "../library/ChartLibraryPlatform.h"
#include "../skin/SkinTargetTraits.h"
#include "../skin/beatoraja/GameplaySkinSourceFormat.h"
#include "../skin/beatoraja/BeatorajaSkinConfiguration.h"
#include "../view/BlockingOverlayView.h"
#include "../view/DropdownView.h"
#include "../view/ScrollView.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <iomanip>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

using namespace settings_scene;

namespace {

View *makeGameplaySkinsColumn(const LayoutMetrics &metrics) {
  auto *column = new View();
  column->setFlexDirection(FlexDirection::Column);
  column->setGap(static_cast<float>(metrics.secondaryGap));
  column->setWidth(static_cast<float>(metrics.cardsWidth));
  return column;
}

Button *makeGameplaySkinAction(const LayoutMetrics &metrics,
                               const i18n::Text &label, bool enabled,
                               std::function<void()> action,
                               const Color &accent = app_theme::cyan()) {
  auto *labelView =
      makeText(label, metrics.smallTextSize, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE);
  constexpr int horizontalContentPadding = 32;
  const int minimumWidth = metrics.compact ? 158 : 184;
  const int contentWidth = std::max(0, labelView->textureWidth());
  auto *button = makeAccentButton(
      std::max(minimumWidth, contentWidth + horizontalContentPadding),
      metrics.actionButtonHeight, labelView, accent);
  button->setEnabled(enabled);
  if (enabled) {
    button->setOnClickListener(std::move(action));
  }
  return button;
}

i18n::Text validationLabel(skin::SkinValidationDisposition disposition) {
  switch (disposition) {
  case skin::SkinValidationDisposition::SelectableGameplay:
    return i18n::message("settings.skins.gameplay_selectable.label");
  case skin::SkinValidationDisposition::UnavailableType:
    return i18n::message("settings.skins.unsupported_skin_type.label");
  case skin::SkinValidationDisposition::Invalid:
    return i18n::message("settings.skins.validation_failed.label");
  }
  return i18n::message("settings.skins.unavailable.label");
}

std::string diagnosticPresentation(const skin::SkinDiagnostic &diagnostic) {
  std::string text = diagnostic.code + ": " + diagnostic.message;
  if (!diagnostic.virtualPath.empty()) {
    text += " • " + diagnostic.virtualPath;
  }
  if (diagnostic.source) {
    text += " • " + diagnostic.source->virtualPath + ":" +
            std::to_string(diagnostic.source->line) + ":" +
            std::to_string(diagnostic.source->column);
  }
  return text;
}

std::string formatViewportComponent(float value) {
  std::ostringstream stream;
  stream << std::fixed << std::setprecision(2) << value;
  return std::move(stream).str();
}

i18n::Text safetyLevelLabel(skin::SkinSafetyLevel level) {
  switch (level) {
  case skin::SkinSafetyLevel::Standard:
    return i18n::message("settings.skins.standard.label");
  case skin::SkinSafetyLevel::BeatorajaCompatibility:
    return i18n::message("settings.skins.beatoraja_compatibility.label");
  case skin::SkinSafetyLevel::Unrestricted:
    return i18n::message("settings.skins.unrestricted.label");
  }
  return i18n::message("settings.skins.standard.label");
}

} // namespace

bool SettingsScene::handleGameplaySkinActionResult(
    skin::ControllerActionResult result) {
  gameplaySkinOperationModal.action(result);
  if (!result.message.empty() &&
      result.accepted && !result.asynchronous) {
    gameplaySkinUiMessage = result.message;
  } else {
    gameplaySkinUiMessage = {};
  }
  if (result.accepted && !result.asynchronous) {
    lastLayoutWidth = -1;
  }
  if (gameplaySkinSettingsController != nullptr) {
    updateGameplaySkinSettingsLiveUi(gameplaySkinSettingsController->snapshot());
  }
  return result.accepted;
}

void SettingsScene::ensureGameplaySkinSettingsController() {
  const auto profileId =
      skin::makeSkinProfileId(context.profileManager.activeProfile().id);
  if (!profileId || !context.skinPackageOperationService ||
      !context.skinDiagnosticHistory || !context.skinCommitCoordinator ||
      !context.gameplaySkinLifecycle ||
      !context.profileSettingsPersistenceCoordinator) {
    if (gameplaySkinSettingsController != nullptr) {
      gameplaySkinSettingsController->close();
      gameplaySkinSettingsController.reset();
    }
    gameplaySkinSettingsProfileId.clear();
    return;
  }

  if (gameplaySkinSettingsController != nullptr &&
      gameplaySkinSettingsProfileId == profileId->opaque &&
      gameplaySkinSettingsOrientation == context.settings.activePresentationOrientation()) {
    return;
  }

  const auto clientId = context.skinCommitCoordinator->createClient();
  if (clientId == 0) {
    if (gameplaySkinSettingsController != nullptr) {
      gameplaySkinSettingsController->close();
      gameplaySkinSettingsController.reset();
    }
    gameplaySkinSettingsProfileId.clear();
    return;
  }
  if (gameplaySkinSettingsController == nullptr) {
    gameplaySkinSettingsController = std::make_unique<
        skin::GameplaySkinSettingsController>(
        skin::GameplaySkinSettingsControllerDependencies{
            .operations = *context.skinPackageOperationService,
            .history = *context.skinDiagnosticHistory,
            .profileId = *profileId,
            .profileOwner = *context.profileSettingsPersistenceCoordinator,
            .profileSnapshots = *context.profileSettingsPersistenceCoordinator,
            .commits = *context.skinCommitCoordinator,
            .clientId = clientId,
            .requestRescan =
                [this]() {
                  if (context.gameplaySkinLifecycle != nullptr) {
                    context.gameplaySkinLifecycle->requestRescan(
                        skin::SkinRescanReason::Explicit);
                  }
                },
            .cancelRescan =
                [this]() {
                  if (context.gameplaySkinLifecycle != nullptr) {
                    context.gameplaySkinLifecycle->cancelRescan();
                  }
                },
            .rescanProgress =
                [this]() {
                  return context.gameplaySkinLifecycle != nullptr
                             ? context.gameplaySkinLifecycle->rescanProgress()
                             : skin::SkinRescanProgress{};
                },
            .requestRevalidation =
                [this](const skin::SkinEntryId &entry) {
                  if (context.gameplaySkinLifecycle != nullptr) {
                    context.gameplaySkinLifecycle->requestRevalidation(entry);
                  }
                },
            .catalogSnapshot =
                [this]() {
                  return context.gameplaySkinLifecycle != nullptr
                             ? context.gameplaySkinLifecycle->catalogSnapshot()
                             : std::shared_ptr<
                                   const skin::SkinPackageCatalogSnapshot>{};
                },
            .beginArchiveHandoff =
                [this]() {
                  return platform_document_handoff::ImportDocumentAsync(
                      {.mimeType = "*/*",
                       .maxBytes = skin::SkinPackagePolicy::maxArchiveBytes},
                      context.temporaryPathCleanupService);
                },
            .beginFolderHandoff =
                [this](PlatformDirectoryImportRequest request) {
                  return platform_document_handoff::ImportDirectoryAsync(
                      std::move(request), context.temporaryPathCleanupService);
                },
            .orientation = context.settings.activePresentationOrientation()});
  } else {
    gameplaySkinSettingsController->profileChanged(*profileId, clientId, context.settings.activePresentationOrientation());
  }
  gameplaySkinSettingsProfileId = profileId->opaque;
  gameplaySkinSettingsOrientation = context.settings.activePresentationOrientation();
  gameplaySkinSettingsLayoutKey.clear();
  gameplaySkinUiMessage = {};
  gameplaySkinOperationModal = {};
  gameplaySkinSafetyDropdownOpen = false;
  gameplaySkinConfigurationDropdownOpenKey.clear();
  gameplaySkinReplaceConfirmationArmed = false;
  gameplaySkinRemovalConfirmationKey.clear();
  gameplaySkinControlsBuiltDisabled = false;
}

void SettingsScene::applyPendingSoundSetFolderPick() {
  if (soundSetFolderPicker == nullptr) {
    return;
  }
  if (soundSetFolderPicker->active()) {
    return;
  }
  const auto pick = soundSetFolderPicker->consume();
  if (!pick || !pick->succeed || pick->path.empty()) {
    return;
  }
  context.settings.skinSelectSoundSetPath = pick->path;
  context.settings.skinSelectSoundSetBookmark = pick->bookmark;
  if (skinSelectSoundSetInput != nullptr) {
    skinSelectSoundSetInput->setEditingText(pick->path);
  }
  gameplaySkinUiMessage = i18n::message("settings.skins.sound_set.folder_updated.message", {{"path", pick->path}});
  if (gameplaySkinUiMessageText != nullptr) {
    gameplaySkinUiMessageText->setLocalizedText(gameplaySkinUiMessage);
  }
  persistSettings();
}

void SettingsScene::updateGameplaySkinSettingsController() {
  ensureGameplaySkinSettingsController();
  if (gameplaySkinSettingsController == nullptr) {
    return;
  }
  if (previewActive) {
    if (const auto target = skin::gameplaySkinSettingsTargetForKeyMode(
            gameplaySkinSettingsController->snapshot(), previewKeyMode)) {
      gameplaySkinSettingsController->setActiveTarget(target->skinType);
    }
  }
  gameplaySkinSettingsController->poll();
  const auto &snapshot = gameplaySkinSettingsController->snapshot();
  if (!snapshot.preparedName) {
    gameplaySkinReplaceConfirmationArmed = false;
  }
  if (!gameplaySkinRemovalConfirmationKey.empty() &&
      std::none_of(snapshot.entries.begin(), snapshot.entries.end(),
                   [this](const auto &entry) {
                     return entry.entry.package.collisionKey ==
                            gameplaySkinRemovalConfirmationKey;
                   })) {
    gameplaySkinRemovalConfirmationKey.clear();
  }
  if ((activeTab == SettingsTab::GameplaySkins || previewActive) &&
      gameplaySkinControlsBuiltDisabled &&
      skin::gameplaySkinSettingsActionAvailability(snapshot).ordinaryActions) {
    lastLayoutWidth = -1;
  }
  if (previewActive && previewSkinReloadReady()) {
    const auto key = skin::gameplaySkinPreviewConfigurationKey(snapshot, previewKeyMode);
    if (key != previewSkinConfigurationKey) {
      previewSkinConfigurationKey = key;
      previewRendererDirty = true;
      lastLayoutWidth = -1;
    }
  }
  if (activeTab == SettingsTab::GameplaySkins || previewActive) {
    auto next = skin::gameplaySkinSettingsLayoutKey(snapshot);
    if (next != gameplaySkinSettingsLayoutKey) {
      gameplaySkinSettingsLayoutKey = std::move(next);
      lastLayoutWidth = -1;
    }
  }
  updateGameplaySkinSettingsLiveUi(snapshot);
}

skin::ConfigOffset SettingsScene::gameplaySkinOffsetForEntry(
    const skin::SkinEntryId &entry, const std::string &name) const {
  if (gameplaySkinSettingsController == nullptr) {
    return {};
  }
  const auto &entries = gameplaySkinSettingsController->snapshot().entries;
  const auto row = std::ranges::find_if(entries, [&entry](const auto &value) {
    return value.entry == entry;
  });
  if (row == entries.end()) {
    return {};
  }
  const auto offset = row->settings.offsets.find(name);
  return offset == row->settings.offsets.end() ? skin::ConfigOffset{}
                                                : offset->second;
}

skin::ViewportSettings SettingsScene::gameplaySkinViewportForEntry(
    const skin::SkinEntryId &entry) const {
  if (gameplaySkinSettingsController == nullptr) {
    return {};
  }
  const auto &entries = gameplaySkinSettingsController->snapshot().entries;
  const auto row = std::ranges::find_if(entries, [&entry](const auto &value) {
    return value.entry == entry;
  });
  return row == entries.end() ? skin::ViewportSettings{}
                              : row->settings.viewport;
}

void SettingsScene::updateGameplaySkinSettingsLiveUi(
    const skin::GameplaySkinSettingsSnapshot &snapshot) {
  if (activeTab != SettingsTab::GameplaySkins && !previewActive) {
    return;
  }

  gameplaySkinOperationModal.update(snapshot);
  if (gameplaySkinStatusText != nullptr) {
    gameplaySkinStatusText->setText(
        snapshot.state == skin::GameplaySkinSettingsState::Error || appearancePage == AppearancePage::Manage
            ? snapshot.statusMessage : std::string{});
  }
  if (gameplaySkinUiMessageText != nullptr) {
    gameplaySkinUiMessageText->setLocalizedText(gameplaySkinUiMessage.resolve() ==
                                               snapshot.statusMessage
                                           ? i18n::Text{}
                                           : gameplaySkinUiMessage);
  }
  if (gameplaySkinConfigurationDigestText != nullptr) {
    const auto selected = snapshot.selectedSkinEntries.find(
        gameplaySkinActiveTraitSkinType);
    const auto row = selected == snapshot.selectedSkinEntries.end()
                         ? snapshot.entries.end()
                         : std::ranges::find_if(
                               snapshot.entries, [&selected](const auto &entry) {
                                 return entry.entry == selected->second;
                               });
    if (row != snapshot.entries.end()) {
      gameplaySkinConfigurationDigestText->setLocalizedText(
          i18n::message("settings.skins.revision.summary",
                        {{"prefix", i18n::message("settings.skins.revision.prefix")},
                         {"revision", row->revisionDigest},
                         {"configuration", row->configurationDigest}}));
    }
  }

  if (!gameplaySkinOperationModal.visible) {
    if (gameplaySkinBusyOverlayRoot != nullptr) {
      gameplaySkinBusyOverlayRoot->setVisible(false);
    }
    return;
  }
  ensureGameplaySkinBusyOverlay(snapshot);
  if (gameplaySkinBusyOverlayRoot != nullptr) {
    gameplaySkinBusyOverlayRoot->setVisible(true);
  }
}

void SettingsScene::ensureGameplaySkinBusyOverlay(
    const skin::GameplaySkinSettingsSnapshot &snapshot) {
  if (rootLayout == nullptr) {
    return;
  }
  if (gameplaySkinBusyOverlayRoot == nullptr) {
    gameplaySkinBusyOverlayRoot = new BlockingOverlayView(
        0, 0, rendering::window_width, rendering::window_height);
    gameplaySkinBusyOverlayRoot->setPositionType(YGPositionTypeAbsolute);
    gameplaySkinBusyOverlayRoot->setPosition(Edge::Left, 0);
    gameplaySkinBusyOverlayRoot->setPosition(Edge::Top, 0);
    gameplaySkinBusyOverlayRoot->setZIndex(1040);
    gameplaySkinBusyOverlayRoot->setFlexDirection(FlexDirection::Column);
    gameplaySkinBusyOverlayRoot->setAlignItems(YGAlignCenter);
    gameplaySkinBusyOverlayRoot->setJustifyContent(YGJustifyCenter);
    gameplaySkinBusyOverlayRoot->setThemedBackgroundColor(app_theme::scrim);

    auto *panel = new View();
    panel->setWidth(std::min(520.0F, rendering::window_width * 0.92F));
    panel->setFlexDirection(FlexDirection::Column);
    panel->setAlignItems(YGAlignStretch);
    panel->setGap(14.0F);
    panel->setPadding(Edge::All, 28.0F);
    panel->setThemedBackgroundColor(app_theme::panelStrong);
    panel->setCornerRadius(app_theme::panelRadius());
    panel->setThemedBorderColor(app_theme::hairline);
    panel->setBorderWidth(1);
    gameplaySkinBusyOverlayTitleText = makeWrappedText({}, 26, app_theme::textPrimary());
    panel->addView(gameplaySkinBusyOverlayTitleText);
    gameplaySkinBusyOverlayStatusText =
        makeWrappedText({}, 20, app_theme::textSecondary());
    gameplaySkinBusyOverlayStatusScroll = new ScrollView();
    gameplaySkinBusyOverlayStatusScroll->setWidthPercent(100.0F);
    gameplaySkinBusyOverlayStatusScroll->setHeight(40.0F);
    gameplaySkinBusyOverlayStatusScroll->setContentPadding(Edge::Right, 12.0F);
    gameplaySkinBusyOverlayStatusScroll->setContentView(gameplaySkinBusyOverlayStatusText);
    panel->addView(gameplaySkinBusyOverlayStatusScroll);
    gameplaySkinBusyOverlayActionText = makeText({}, 20, app_theme::textPrimary(),
                                                TextView::CENTER, TextView::MIDDLE);
    gameplaySkinBusyOverlayCancelButton = makeControlButton(
        180, 60, gameplaySkinBusyOverlayActionText);
    gameplaySkinBusyOverlayCancelButton->setOnClickListener([this]() {
      if (!gameplaySkinOperationModal.busy) {
        gameplaySkinOperationModal.dismiss();
        if (gameplaySkinBusyOverlayRoot != nullptr)
          gameplaySkinBusyOverlayRoot->setVisible(false);
        return;
      }
      if (gameplaySkinSettingsController != nullptr) {
        gameplaySkinSettingsController->cancelRescan();
        updateGameplaySkinSettingsLiveUi(
            gameplaySkinSettingsController->snapshot());
      }
    });
    panel->addView(gameplaySkinBusyOverlayCancelButton);
    gameplaySkinBusyOverlayRoot->addView(panel);
    rootLayout->addView(gameplaySkinBusyOverlayRoot);
  }

  const bool busy = gameplaySkinOperationModal.busy;
  std::string message = busy ? snapshot.statusMessage : gameplaySkinOperationModal.error;
  if (busy && snapshot.hasPackageProgress) {
    const std::string progress =
        skin::gameplaySkinPackageProgressDisplayText(snapshot.progress);
    if (!progress.empty()) {
      message += message.empty() ? progress : "\n" + progress;
    }
  }
  if (busy && snapshot.rescanProgress.phase != skin::SkinRescanProgressPhase::Idle &&
      snapshot.rescanProgress.phase !=
          skin::SkinRescanProgressPhase::Succeeded &&
      snapshot.rescanProgress.phase !=
          skin::SkinRescanProgressPhase::Failed) {
    const std::string progress =
        skin::gameplaySkinRescanProgressDisplayText(snapshot.rescanProgress);
    if (!progress.empty()) {
      message += message.empty() ? progress : "\n" + progress;
    }
  }
  if (gameplaySkinBusyOverlayStatusText != nullptr) {
    const bool messageChanged = gameplaySkinBusyOverlayStatusText->getText() != message;
    gameplaySkinBusyOverlayStatusText->setText(message);
    if (messageChanged) {
      gameplaySkinBusyOverlayStatusScroll->refreshContentLayout();
      const float maximumHeight = std::clamp(
          rendering::window_height * 0.85F - 220.0F, 40.0F, 240.0F);
      gameplaySkinBusyOverlayStatusScroll->setHeight(std::min(
          maximumHeight, static_cast<float>(gameplaySkinBusyOverlayStatusText->getHeight())));
      gameplaySkinBusyOverlayStatusScroll->setScrollOffset(0);
    }
    gameplaySkinBusyOverlayStatusText->setThemedColor(busy ? app_theme::textSecondary : app_theme::coral);
  }
  gameplaySkinBusyOverlayTitleText->setLocalizedText(i18n::message(
      busy ? "settings.skins.updating_skins.label" : "settings.skins.operation_failed.label"));
  gameplaySkinBusyOverlayActionText->setLocalizedText(i18n::message(
      busy ? "settings.skins.cancel.label" : "settings.skins.close.label"));
  if (gameplaySkinBusyOverlayCancelButton != nullptr) {
    gameplaySkinBusyOverlayCancelButton->setVisible(!busy || snapshot.canCancel);
  }
}

bool SettingsScene::gameplaySkinTraitsRuntimeAvailable() const noexcept {
  return skin::gameplaySkinTraitsRuntimeAvailable(
      skin::luaGameplaySkinsAvailable(),
      gameplaySkinSettingsController != nullptr);
}

DropdownView *SettingsScene::buildGameplaySkinSelectionDropdown(
    const LayoutMetrics &metrics, int skinType,
    const skin::GameplaySkinSelection &selection, bool ordinaryActionsEnabled,
    float menuWidth) {
  const auto &selectableRows = selection.entries;
  const auto *selectedRow = selection.selectedRow;
  const bool followsOriginal = selection.followsOriginal;
  std::vector<skin::SkinEntryId> dropdownEntries;
  std::vector<DropdownView::Option> dropdownOptions = {
      {.id = "", .label = i18n::message("settings.skins.built_in.label"), .available = ordinaryActionsEnabled},
  };
  if (skinType == -5 || skinType == -7) {
    dropdownOptions.push_back({.id = "@follow-original",
        .label = i18n::message("settings.skins.follow_original.label",
            {{"mode", skinType == -5 ? "5K1S" : "7K1S"}}),
        .available = ordinaryActionsEnabled});
  }
  dropdownEntries.reserve(selectableRows.size());
  for (const auto *candidate : selectableRows) {
    dropdownEntries.push_back(candidate->entry);
    const std::string displayName = candidate->metadata.displayName.empty()
                                        ? candidate->entry.packageRelativePath
                                        : candidate->metadata.displayName;
    dropdownOptions.push_back(
        {.id = candidate->entry.collisionKey,
         .label = displayName + " — " + candidate->entry.package.directoryName,
         .available = ordinaryActionsEnabled});
  }
  auto *skinDropdown = new DropdownView(
      {.onOpenChanged =
           [this](bool open) {
             gameplaySkinTraitDropdownOpen = open;
           },
       .onOptionSelectedResult =
           [this, skinType,
            entries = std::move(dropdownEntries)](const std::string &id) {
             if (calibrationActive) {
               calibrationMeasuring = false;
               calibrationSamples.reset();
             }
             gameplaySkinTraitDropdownOpen = false;
             gameplaySkinConfigurationDropdownOpenKey.clear();
             if (id == "@follow-original") {
               return handleGameplaySkinActionResult(
                   gameplaySkinSettingsController->followGameplayTrait(skinType));
             }
             if (id.empty()) {
               return handleGameplaySkinActionResult(
                   gameplaySkinSettingsController->clearGameplayTrait(skinType));
             }
             const auto selectedEntry = std::ranges::find_if(
                 entries, [&id](const auto &entry) {
                   return entry.collisionKey == id;
                 });
             if (selectedEntry != entries.end()) {
               return handleGameplaySkinActionResult(
                   gameplaySkinSettingsController->selectGameplayTrait(
                       skinType, *selectedEntry));
             }
             return false;
           }},
      overlayPortal);
  skinDropdown->refresh(
      {.label = "",
       .selectedId = followsOriginal ? "@follow-original" : selectedRow ? selectedRow->entry.collisionKey : "",
       .options = std::move(dropdownOptions),
       .open = gameplaySkinTraitDropdownOpen,
       .enabled = ordinaryActionsEnabled,
       .menuWidth = menuWidth});
  return skinDropdown;
}

void SettingsScene::appendCustomSectionActions(View *body, const LayoutMetrics &metrics,
    const skin::GameplaySkinEntryRow &row, skin::EntrySettingsSection section,
    const i18n::Text &label, bool enabled) {
  const int targetType = previewActive
      ? skin::gameplaySkinSettingsTargetForKeyMode(gameplaySkinSettingsController->snapshot(), previewKeyMode)
            .value_or(skin::SkinTargetTrait{}).skinType
      : gameplaySkinActiveTraitSkinType;
  const auto target = skin::skinTargetTraitForType(targetType);
  const auto title = row.metadata.displayName.empty() ? row.entry.packageRelativePath : row.metadata.displayName;
  const auto scope = i18n::message("settings.clarity.mode_scope", {{"skin", title},
      {"mode", target ? std::string(target->label) : std::to_string(targetType)},
      {"layout", orientationLabel(context.settings.activePresentationOrientation())}});
  body->addView(makeWrappedText(i18n::message("settings.clarity.copy_defaults"),
      metrics.smallTextSize, app_theme::textMuted()));
  appendSectionActions(body, metrics, "custom:" + row.entry.package.collisionKey + ":" +
      row.entry.packageRelativePath + ":" + std::to_string(targetType) + ":" + std::to_string(static_cast<int>(section)),
      label, scope, enabled, [this, entry = row.entry, targetType, section](bool copy) {
        if (!gameplaySkinSettingsController) return;
        const auto currentTarget = previewActive
            ? skin::gameplaySkinSettingsTargetForKeyMode(gameplaySkinSettingsController->snapshot(), previewKeyMode)
                  .value_or(skin::SkinTargetTrait{}).skinType
            : gameplaySkinActiveTraitSkinType;
        if (targetType != currentTarget) return;
        gameplaySkinSettingsController->setActiveTarget(targetType);
        handleGameplaySkinActionResult(gameplaySkinSettingsController->editSection(entry, section,
            copy ? std::optional{settings_edit::otherOrientation(context.settings.activePresentationOrientation())}
                 : std::nullopt));
        lastLayoutWidth = -1;
      });
}

void SettingsScene::appendGameplaySkinTimingSettings(
    View *entryBody, const LayoutMetrics &metrics,
    const skin::GameplaySkinEntryRow &row, bool ordinaryActionsEnabled) {
  const auto target = skin::skinTargetTraitForType(row.metadata.skinType);
  if (!target || target->kind != skin::SkinTargetKind::Gameplay) {
    return;
  }
  entryBody->addView(makeWrappedText(i18n::message("settings.clarity.timing"),
      metrics.bodyTextSize, app_theme::cyan()));
  entryBody->addView(makeWrappedText(i18n::message("settings.clarity.timing_hint"),
      metrics.smallTextSize, app_theme::textSecondary()));
  if (skin::gameplaySkinSourceFormatForPath(row.entry.packageRelativePath) == skin::GameplaySkinSourceFormat::Lr2) {
    entryBody->addView(makeWrappedText(i18n::message("settings.clarity.lr2_hint"),
        metrics.smallTextSize, app_theme::textSecondary()));
  }
  using Criteria = AppSettings::JudgementTimingDisplayCriteria;
  const auto appendCriteria = [&](const i18n::Text &label, Criteria selected,
                                 auto setter) {
    entryBody->addView(makeWrappedText(
        label, metrics.smallTextSize, app_theme::textSecondary()));
    auto *choice = new ChoiceControlView(
        [this, entry = row.entry, setter](const std::string &id) {
          return handleGameplaySkinActionResult(
              (gameplaySkinSettingsController.get()->*setter)(
                  entry, static_cast<Criteria>(std::stoi(id))));
        }, overlayPortal, metrics.smallTextSize, metrics.actionButtonHeight);
    std::vector<DropdownView::Option> options;
    for (const auto criteria : {Criteria::PGreatOrBelow, Criteria::GreatOrBelow,
                               Criteria::GoodOrBelow, Criteria::BadOrBelow,
                               Criteria::Off}) {
      options.push_back({.id = std::to_string(static_cast<int>(criteria)),
                         .label = formatJudgementTimingDisplayCriteriaLabel(criteria)});
    }
    choice->refresh({.selectedId = std::to_string(static_cast<int>(selected)),
                     .options = std::move(options),
                     .enabled = ordinaryActionsEnabled});
    entryBody->addView(choice);
  };
  appendCriteria(i18n::message("settings.clarity.fastslow_condition"), row.settings.fastSlowCriteria,
                 &skin::GameplaySkinSettingsController::setFastSlowCriteria);
  appendCriteria(i18n::message("settings.clarity.ms_condition"), row.settings.millisecondsCriteria,
                 &skin::GameplaySkinSettingsController::setMillisecondsCriteria);
  appendCustomSectionActions(entryBody, metrics, row, skin::EntrySettingsSection::Timing,
      i18n::message("settings.clarity.timing"), ordinaryActionsEnabled);
}

void SettingsScene::appendGameplaySkinCatalogSettings(
    View *entryBody, const LayoutMetrics &metrics,
    const skin::GameplaySkinEntryRow &row, bool ordinaryActionsEnabled) {
  entryBody->addView(makeWrappedText(i18n::message("settings.clarity.options"),
      metrics.bodyTextSize, app_theme::cyan()));
  const auto appendOption = [&](const auto &option) {
    if (option.choices.empty()) {
      return;
    }
    auto selected = option.choices.begin();
    if (const auto configured = row.settings.options.find(option.name);
        configured != row.settings.options.end()) {
      if (const auto match =
              std::find_if(option.choices.begin(), option.choices.end(),
                           [&](const auto &choice) {
                             return choice.value == configured->second;
                           });
          match != option.choices.end()) {
        selected = match;
      }
    } else if (const auto match =
                   std::find_if(option.choices.begin(), option.choices.end(),
                                [&](const auto &choice) {
                                  return choice.label == option.defaultLabel;
                                });
               match != option.choices.end()) {
      selected = match;
    }
    const auto selectedIndex = static_cast<std::size_t>(
        std::distance(option.choices.begin(), selected));
    {
      const std::string dropdownKey =
          row.entry.collisionKey + "|option|" + option.name;
      std::vector<DropdownView::Option> options;
      std::vector<int> values;
      options.reserve(option.choices.size());
      values.reserve(option.choices.size());
      for (std::size_t index = 0; index < option.choices.size(); ++index) {
        options.push_back(
            {.id = std::to_string(index),
             .label = option.choices[index].label,
             .available = ordinaryActionsEnabled});
        values.push_back(option.choices[index].value);
      }
      auto *dropdown = new DropdownView(
          {.onOpenChanged =
               [this, dropdownKey](bool open) {
                 gameplaySkinConfigurationDropdownOpenKey =
                     open ? dropdownKey : std::string{};
               },
           .onOptionSelectedResult =
               [this, entry = row.entry, name = option.name,
                values = std::move(values)](const std::string &id) {
                 gameplaySkinConfigurationDropdownOpenKey.clear();
                 std::size_t index = 0;
                 const auto parsed = std::from_chars(
                     id.data(), id.data() + id.size(), index);
                 if (parsed.ec == std::errc{} &&
                     parsed.ptr == id.data() + id.size() &&
                     index < values.size()) {
                   return handleGameplaySkinActionResult(
                       gameplaySkinSettingsController->setOption(
                           entry, name, values[index]));
                 }
                 return false;
               }},
          overlayPortal);
      dropdown->refresh(
          {.label = "",
           .selectedId = std::to_string(selectedIndex),
           .options = std::move(options),
           .open = gameplaySkinConfigurationDropdownOpenKey == dropdownKey,
           .enabled = ordinaryActionsEnabled,
           .menuWidth = 0.0f});
      auto *dropdownRow = new View();
      dropdownRow->setFlexDirection(FlexDirection::Row);
      dropdownRow->setFlexWrap(YGWrapWrap);
      dropdownRow->setAlignItems(YGAlignCenter);
      dropdownRow->setGap(metrics.compact ? 8.0f : 10.0f);
      auto *dropdownLabel =
          makeText(option.name, metrics.smallTextSize,
                   app_theme::textSecondary(), TextView::LEFT,
                   TextView::MIDDLE);
      dropdownLabel->setMinWidth(0.0f);
      dropdownLabel->setFlexShrink(1.0f);
      dropdownRow->addView(dropdownLabel);
      dropdownRow->addView(dropdown);
      entryBody->addView(dropdownRow);
    }
  };

  const auto appendFile = [&](const auto &file) {
    if (file.choices.empty()) {
      return;
    }
    std::string selected = file.defaultValue;
    if (const auto configured = row.settings.filePaths.find(file.name);
        configured != row.settings.filePaths.end()) {
      selected = configured->second;
    }
    auto current =
        std::find(file.choices.begin(), file.choices.end(), selected);
    if (current == file.choices.end()) {
      current = file.choices.begin();
    }
    const auto selectedIndex = static_cast<std::size_t>(
        std::distance(file.choices.begin(), current));
    {
      const std::string dropdownKey =
          row.entry.collisionKey + "|file|" + file.name;
      std::vector<DropdownView::Option> options;
      options.reserve(file.choices.size());
      for (std::size_t index = 0; index < file.choices.size(); ++index) {
        options.push_back(
            {.id = std::to_string(index),
             .label = file.choices[index],
             .available = ordinaryActionsEnabled});
      }
      auto *dropdown = new DropdownView(
          {.onOpenChanged =
               [this, dropdownKey](bool open) {
                 gameplaySkinConfigurationDropdownOpenKey =
                     open ? dropdownKey : std::string{};
               },
           .onOptionSelectedResult =
               [this, entry = row.entry, name = file.name,
                choices = file.choices](const std::string &id) {
                 gameplaySkinConfigurationDropdownOpenKey.clear();
                 std::size_t index = 0;
                 const auto parsed = std::from_chars(
                     id.data(), id.data() + id.size(), index);
                 if (parsed.ec == std::errc{} &&
                     parsed.ptr == id.data() + id.size() &&
                     index < choices.size()) {
                   return handleGameplaySkinActionResult(
                       gameplaySkinSettingsController->setFileChoice(
                           entry, name, choices[index]));
                 }
                 return false;
               }},
          overlayPortal);
      dropdown->refresh(
          {.label = "",
           .selectedId = std::to_string(selectedIndex),
           .options = std::move(options),
           .open = gameplaySkinConfigurationDropdownOpenKey == dropdownKey,
           .enabled = ordinaryActionsEnabled,
           .menuWidth = 0.0f});
      auto *dropdownRow = new View();
      dropdownRow->setFlexDirection(FlexDirection::Row);
      dropdownRow->setFlexWrap(YGWrapWrap);
      dropdownRow->setAlignItems(YGAlignCenter);
      dropdownRow->setGap(metrics.compact ? 8.0f : 10.0f);
      auto *dropdownLabel =
          makeText(file.name, metrics.smallTextSize, app_theme::textSecondary(),
                   TextView::LEFT, TextView::MIDDLE);
      dropdownLabel->setMinWidth(0.0f);
      dropdownLabel->setFlexShrink(1.0f);
      dropdownRow->addView(dropdownLabel);
      dropdownRow->addView(dropdown);
      entryBody->addView(dropdownRow);
    }
  };

  const auto appendOffset = [&](const auto &offset) {
    skin::ConfigOffset configured{};
    if (const auto saved = row.settings.offsets.find(offset.name);
        saved != row.settings.offsets.end()) {
      configured = saved->second;
    }
    auto *offsetControls = new View();
    offsetControls->setFlexDirection(FlexDirection::Row);
    offsetControls->setFlexWrap(YGWrapWrap);
    offsetControls->setGap(metrics.compact ? 8.0f : 10.0f);
    offsetControls->addView(makeWrappedText(
        offset.name, metrics.smallTextSize, app_theme::textSecondary()));
    auto addOffsetComponent =
        [this, &metrics, &row, ordinaryActionsEnabled, offsetControls,
         &offset,
         configured](const i18n::Text &label, skin::OffsetPermissionMask permission,
                     int skin::ConfigOffset::*member) {
          if ((offset.permissions & permission) == 0) {
            return;
          }
          auto *group = new View();
          group->setFlexDirection(FlexDirection::Column);
          group->setGap(metrics.compact ? 4.0f : 6.0f);
          group->addView(makeWrappedText(label, metrics.smallTextSize,
                                         app_theme::textSecondary()));
          auto *input =
              makeTextInput(metrics, metrics.compact ? 96 : 112);
          input->setEditingText(std::to_string(configured.*member));
          if (ordinaryActionsEnabled) {
            input->onEditingFinished(
                [this, input, entry = row.entry, name = offset.name,
                 member](const std::string &) {
                  auto configured = gameplaySkinOffsetForEntry(entry, name);
                  const int value = skin::gameplaySkinSanitizedOffsetComponent(
                      input->getText(), configured.*member);
                  configured.*member = value;
                  if (handleGameplaySkinActionResult(
                          gameplaySkinSettingsController->setOffset(
                              entry, name, configured))) {
                    input->setEditingText(std::to_string(value));
                  }
                });
          }
          group->addView(input);
          offsetControls->addView(group);
        };
    addOffsetComponent("X", skin::kOffsetPermissionX, &skin::ConfigOffset::x);
    addOffsetComponent("Y", skin::kOffsetPermissionY, &skin::ConfigOffset::y);
    addOffsetComponent("W", skin::kOffsetPermissionW, &skin::ConfigOffset::w);
    addOffsetComponent("H", skin::kOffsetPermissionH, &skin::ConfigOffset::h);
    addOffsetComponent("R", skin::kOffsetPermissionR, &skin::ConfigOffset::r);
    addOffsetComponent("A", skin::kOffsetPermissionA, &skin::ConfigOffset::a);
    entryBody->addView(offsetControls);
  };

  for (const auto &catalogItem :
       skin::gameplaySkinSettingsCatalogItems(row.metadata)) {
    switch (catalogItem.kind) {
    case skin::GameplaySkinCatalogItemKind::CategoryHeading:
      entryBody->addView(makeWrappedText(
          catalogItem.label, metrics.bodyTextSize, app_theme::cyan()));
      break;
    case skin::GameplaySkinCatalogItemKind::Separator: {
      auto *separator = new View();
      separator->setHeight(metrics.compact ? 8.0f : 10.0f);
      entryBody->addView(separator);
      break;
    }
    case skin::GameplaySkinCatalogItemKind::Option:
      if (catalogItem.declarationIndex < row.metadata.options.size()) {
        appendOption(row.metadata.options[catalogItem.declarationIndex]);
      }
      break;
    case skin::GameplaySkinCatalogItemKind::File:
      if (catalogItem.declarationIndex < row.metadata.files.size()) {
        appendFile(row.metadata.files[catalogItem.declarationIndex]);
      }
      break;
    case skin::GameplaySkinCatalogItemKind::Offset:
      if (catalogItem.declarationIndex < row.metadata.offsets.size()) {
        appendOffset(row.metadata.offsets[catalogItem.declarationIndex]);
      }
      break;
    }
  }
  appendCustomSectionActions(entryBody, metrics, row, skin::EntrySettingsSection::Options,
      i18n::message("settings.clarity.options"), ordinaryActionsEnabled);

}

void SettingsScene::appendGameplaySkinViewportSettings(
    View *entryBody, const LayoutMetrics &metrics,
    const skin::GameplaySkinEntryRow &row, bool ordinaryActionsEnabled) {
  entryBody->addView(makeWrappedText(i18n::message("settings.clarity.framing"),
      metrics.bodyTextSize, app_theme::cyan()));
  const auto target = skin::skinTargetTraitForType(row.metadata.skinType);
  if (target && target->kind == skin::SkinTargetKind::Gameplay) {
    entryBody->addView(makeWrappedText(
        i18n::message("settings.skins.play_area.label"), metrics.smallTextSize,
        app_theme::textSecondary()));
    auto *framing = new View();
    framing->setFlexDirection(FlexDirection::Row);
    framing->setFlexWrap(YGWrapWrap);
    framing->setGap(metrics.compact ? 8.0f : 10.0f);
    const auto &saved = row.settings.viewport;
    for (int mode = 0; mode < 3; ++mode) {
      const bool selected = mode == 0 ? !saved.centerPlayArea
                            : saved.centerPlayArea && saved.keepHudFixed == (mode == 2);
      framing->addView(makeGameplaySkinAction(
          metrics, i18n::message(mode == 0 ? "settings.skins.play_area.original"
                                 : mode == 1 ? "settings.skins.play_area.whole"
                                             : "settings.skins.play_area.only"),
          ordinaryActionsEnabled,
          [this, entry = row.entry, mode]() {
            auto viewport = gameplaySkinViewportForEntry(entry);
            viewport.centerPlayArea = mode != 0;
            viewport.keepHudFixed = mode == 2;
            handleGameplaySkinActionResult(
                gameplaySkinSettingsController->setViewport(entry, viewport));
          }, selected ? app_theme::lime() : app_theme::textSecondary()));
    }
    entryBody->addView(framing);
    auto *zoomRow = new View();
    zoomRow->setFlexDirection(FlexDirection::Row);
    zoomRow->setFlexWrap(YGWrapWrap);
    zoomRow->setGap(metrics.compact ? 8.0f : 10.0f);
    zoomRow->addView(makeWrappedText(
        i18n::message("settings.skins.play_area.zoom",
                      {{"percent", std::to_string(static_cast<int>(std::lround(saved.playAreaZoom * 100.0F)))}}),
        metrics.smallTextSize, app_theme::textSecondary()));
    for (const float step : {-0.1F, 0.1F}) {
      zoomRow->addView(makeGameplaySkinAction(
          metrics, i18n::message(step < 0 ? "settings.skins.play_area.zoom_out"
                                         : "settings.skins.play_area.zoom_in"),
          ordinaryActionsEnabled && saved.centerPlayArea,
          [this, entry = row.entry, step]() {
            auto viewport = gameplaySkinViewportForEntry(entry);
            viewport.playAreaZoom = std::clamp(
                std::round((viewport.playAreaZoom + step) * 10.0F) / 10.0F,
                skin::SkinProfileSettingsPolicy::minPlayAreaZoom,
                skin::SkinProfileSettingsPolicy::maxPlayAreaZoom);
            handleGameplaySkinActionResult(
                gameplaySkinSettingsController->setViewport(entry, viewport));
          }));
    }
    entryBody->addView(zoomRow);
    auto *paddingRow = new View();
    paddingRow->setFlexDirection(FlexDirection::Row);
    paddingRow->setFlexWrap(YGWrapWrap);
    paddingRow->setGap(metrics.compact ? 8.0f : 10.0f);
    paddingRow->addView(makeWrappedText(
        i18n::message("settings.skins.play_area.bottom_padding",
                      {{"percent", formatViewportComponent(saved.playAreaBottomPaddingPercent)}}),
        metrics.smallTextSize, app_theme::textSecondary()));
    for (const float step : {-1.0F, 1.0F}) {
      paddingRow->addView(makeGameplaySkinAction(
          metrics, i18n::message(step < 0 ? "settings.skins.play_area.bottom_padding_decrease"
                                         : "settings.skins.play_area.bottom_padding_increase"),
          ordinaryActionsEnabled && saved.centerPlayArea,
          [this, entry = row.entry, step]() {
            auto viewport = gameplaySkinViewportForEntry(entry);
            viewport.playAreaBottomPaddingPercent = std::clamp(
                viewport.playAreaBottomPaddingPercent + step,
                skin::SkinProfileSettingsPolicy::minPlayAreaBottomPaddingPercent,
                skin::SkinProfileSettingsPolicy::maxPlayAreaBottomPaddingPercent);
            handleGameplaySkinActionResult(
                gameplaySkinSettingsController->setViewport(entry, viewport));
          }));
    }
    entryBody->addView(paddingRow);
    entryBody->addView(makeWrappedText(
        i18n::message("settings.skins.play_area.bottom_padding_hint"), metrics.smallTextSize,
        app_theme::textMuted()));
    entryBody->addView(makeWrappedText(
        i18n::message("settings.skins.play_area.hint"), metrics.smallTextSize,
        app_theme::textMuted()));
  }
  auto *customViewport = new View();
  customViewport->setFlexDirection(FlexDirection::Row);
  customViewport->setFlexWrap(YGWrapWrap);
  customViewport->setGap(metrics.compact ? 8.0f : 10.0f);
  customViewport->addView(makeGameplaySkinAction(
      metrics, i18n::message("settings.skins.custom_base_fit.label"), ordinaryActionsEnabled,
      [this, entry = row.entry]() {
        const auto viewport = skin::gameplaySkinViewportWithCustomBase(
            gameplaySkinViewportForEntry(entry),
            skin::CustomViewportBase::Fit);
        handleGameplaySkinActionResult(
            gameplaySkinSettingsController->setViewport(entry, viewport));
      }));
  customViewport->addView(makeGameplaySkinAction(
      metrics, i18n::message("settings.skins.custom_base_stretch.label"), ordinaryActionsEnabled,
      [this, entry = row.entry]() {
        const auto viewport = skin::gameplaySkinViewportWithCustomBase(
            gameplaySkinViewportForEntry(entry),
            skin::CustomViewportBase::Stretch);
        handleGameplaySkinActionResult(
            gameplaySkinSettingsController->setViewport(entry, viewport));
      }));
  auto addViewportComponent = [this, &metrics, &row, ordinaryActionsEnabled,
                               customViewport](const i18n::Text &label, float value,
                                               bool scale, bool horizontal) {
    auto *group = new View();
    group->setFlexDirection(FlexDirection::Column);
    group->setGap(metrics.compact ? 4.0f : 6.0f);
    group->addView(makeWrappedText(label, metrics.smallTextSize,
                                   app_theme::textSecondary()));
    auto *input = makeTextInput(metrics, metrics.compact ? 132 : 156);
    input->setEditingText(formatViewportComponent(value));
    if (ordinaryActionsEnabled) {
      input->onEditingFinished([this, input, entry = row.entry, scale,
                                horizontal](const std::string &) {
        const float minimum =
            scale ? skin::SkinProfileSettingsPolicy::minCustomScale
                  : skin::SkinProfileSettingsPolicy::minCustomTranslation;
        const float maximum =
            scale ? skin::SkinProfileSettingsPolicy::maxCustomScale
                  : skin::SkinProfileSettingsPolicy::maxCustomTranslation;
        auto viewport = gameplaySkinViewportForEntry(entry);
        float &component =
            scale ? (horizontal ? viewport.scaleX : viewport.scaleY)
                  : (horizontal ? viewport.translateX : viewport.translateY);
        component = skin::gameplaySkinSanitizedViewportComponent(
            input->getText(), component, minimum, maximum);
        viewport = skin::gameplaySkinViewportWithMode(
            viewport, skin::ViewportMode::Custom);
        if (handleGameplaySkinActionResult(
                gameplaySkinSettingsController->setViewport(entry, viewport))) {
          input->setEditingText(formatViewportComponent(component));
        }
      });
    }
    group->addView(input);
    customViewport->addView(group);
  };
  addViewportComponent(i18n::message("settings.skins.custom_x.label"), row.settings.viewport.translateX, false,
                       true);
  addViewportComponent(i18n::message("settings.skins.custom_y.label"), row.settings.viewport.translateY, false,
                       false);
  addViewportComponent(i18n::message("settings.skins.custom_width.label"), row.settings.viewport.scaleX, true,
                       true);
  addViewportComponent(i18n::message("settings.skins.custom_height.label"), row.settings.viewport.scaleY, true,
                       false);
  entryBody->addView(customViewport);

  auto *actions = new View();
  actions->setFlexDirection(FlexDirection::Row);
  actions->setFlexWrap(YGWrapWrap);
  actions->setGap(metrics.compact ? 8.0f : 10.0f);
  actions->addView(makeGameplaySkinAction(
      metrics, i18n::message("settings.skins.fit.label"), ordinaryActionsEnabled,
      [this, entry = row.entry]() {
        const auto viewport = skin::gameplaySkinViewportWithMode(
            gameplaySkinViewportForEntry(entry), skin::ViewportMode::Fit);
        handleGameplaySkinActionResult(
            gameplaySkinSettingsController->setViewport(entry, viewport));
      }));
  actions->addView(makeGameplaySkinAction(
      metrics, i18n::message("settings.skins.stretch.label"), ordinaryActionsEnabled,
      [this, entry = row.entry]() {
        const auto viewport = skin::gameplaySkinViewportWithMode(
            gameplaySkinViewportForEntry(entry),
            skin::ViewportMode::Stretch);
        handleGameplaySkinActionResult(
            gameplaySkinSettingsController->setViewport(entry, viewport));
      }));
  actions->addView(makeGameplaySkinAction(
      metrics, i18n::message("settings.skins.custom.label"), ordinaryActionsEnabled,
      [this, entry = row.entry]() {
        const auto viewport = skin::gameplaySkinViewportWithMode(
            gameplaySkinViewportForEntry(entry), skin::ViewportMode::Custom);
        handleGameplaySkinActionResult(
            gameplaySkinSettingsController->setViewport(entry, viewport));
      }));
  entryBody->addView(actions);
  appendCustomSectionActions(entryBody, metrics, row, skin::EntrySettingsSection::Framing,
      i18n::message("settings.clarity.framing"), ordinaryActionsEnabled);
}

View *SettingsScene::buildGameplaySkinsTab(const LayoutMetrics &metrics) {
  gameplaySkinControlsBuiltDisabled = false;
  auto *column = makeGameplaySkinsColumn(metrics);
  if (gameplaySkinSettingsController && gameplaySkinSettingsController->snapshot().preparedName)
    appearancePage = AppearancePage::Manage;
  appendAppearanceNavigation(column, metrics);
  if (appearancePage == AppearancePage::Overlays) {
    appendSharedOverlaySettings(column, metrics);
    return column;
  }
  if (appearancePage == AppearancePage::BuiltIn) {
    appendBuiltInSkinFallbackSettings(column, metrics);
    appendScratchlessFallbackSettings(column, metrics);
    return column;
  }

  if (!gameplaySkinTraitsRuntimeAvailable()) {
    auto *body = new View();
    body->setFlexDirection(FlexDirection::Column);
    body->setGap(static_cast<float>(metrics.cardGap));
    std::string availabilityDiagnostic;
    if (context.skinRecoveryResult &&
        !context.skinRecoveryResult->diagnostics.empty()) {
      availabilityDiagnostic = " " + diagnosticPresentation(
          context.skinRecoveryResult->diagnostics.front());
    }
    body->addView(makeWrappedText(
        i18n::message("settings.skins.unavailable.summary",
                      {{"notice", i18n::message("settings.skins.service.unavailable_builtin_notice")},
                       {"diagnostic", availabilityDiagnostic},
                       {"controls", i18n::message("settings.skins.builtin_controls.availability_suffix")}}),
        metrics.bodyTextSize, app_theme::textSecondary()));
    const bool canRetryStartup =
        skin::luaGameplaySkinsAvailable() && context.skinRecoveryResult &&
        context.skinRecoveryResult->disposition ==
            skin::SkinRecoveryDisposition::Failed;
    if (canRetryStartup) {
      body->addView(makeGameplaySkinAction(
          metrics, i18n::message("settings.skins.retry_startup.label"), true, [this]() {
            const bool recovered = context.retryGameplaySkinServices();
            gameplaySkinUiMessage = recovered
                                      ? i18n::message("settings.skins.gameplay_skin_services_restarted.message")
                                      : i18n::message("settings.skins.gameplay_skin_services_remain_unavailable.message");
            ensureGameplaySkinSettingsController();
            lastLayoutWidth = -1;
          }));
    }
    column->addView(makeCard(metrics, i18n::message("settings.skins.skins.label"), i18n::message("settings.skins.availability.label"), body,
                             metrics.modeCardHeight, metrics.cardsWidth));
    appendAppearanceShortcut(column, metrics, AppearancePage::BuiltIn);
    return column;
  }

  gameplaySkinSettingsController->setActiveTarget(gameplaySkinActiveTraitSkinType);
  const auto &snapshot = gameplaySkinSettingsController->snapshot();
  const auto actionAvailability =
      skin::gameplaySkinSettingsActionAvailability(snapshot);
  const bool ordinaryActionsEnabled = actionAvailability.ordinaryActions;
  gameplaySkinControlsBuiltDisabled = !ordinaryActionsEnabled;
  auto rerender = [this]() { lastLayoutWidth = -1; };

  if (appearancePage == AppearancePage::Manage) {
    auto *overview = new View();
    overview->setFlexDirection(FlexDirection::Column);
    overview->setGap(static_cast<float>(metrics.cardGap));
    overview->addView(makeWrappedText(
        i18n::message("settings.skins.catalog.compatibility_description"),
        metrics.bodyTextSize, app_theme::textSecondary()));
    // Storage components identify the canonical directory, not its UI label.
    const std::filesystem::path visibleSkinRoot =
        context.skinStorageRoots ? context.skinStorageRoots->visiblePackages
                                 : Utils::GetDocumentsPath("Skins");
    std::string visibleSkinFolder = Utils::GetStoragePathUtf8RelativeToDocuments(
        visibleSkinRoot, "Skins");
    if (visibleSkinFolder.empty()) {
      visibleSkinFolder = "Documents/Skins";
    }
    overview->addView(makeWrappedText(i18n::message("settings.skins.files_location", {{"path", visibleSkinFolder}}),
                                      metrics.smallTextSize,
                                      app_theme::textMuted()));
    MusicSelectToolbarMode toolbarMode;
    {
      std::lock_guard lock(context.applicationUiStateMutex);
      toolbarMode = context.applicationUiState.musicSelectToolbar.mode;
    }
    const auto setToolbarHidden = [this](bool hidden) {
      {
        std::lock_guard lock(context.applicationUiStateMutex);
        context.applicationUiState.musicSelectToolbar.mode =
            hidden ? MusicSelectToolbarMode::Hidden
                   : MusicSelectToolbarMode::Expanded;
      }
      std::string diagnostic;
      if (!context.saveApplicationUiState(&diagnostic)) {
        gameplaySkinUiMessage = diagnostic.empty()
                                    ? i18n::message("settings.skins.toolbar_visibility_failed_saved.message")
                                    : i18n::Text(diagnostic);
        if (gameplaySkinUiMessageText != nullptr) {
          gameplaySkinUiMessageText->setLocalizedText(gameplaySkinUiMessage);
        }
      }
    };
    overview->addView(makeGameplaySkinChoiceRow(
        metrics, overlayPortal, i18n::message("settings.skins.music_select_toolbar.label"), true,
        {{.label = i18n::message("settings.skins.visible.label"),
          .selected = toolbarMode != MusicSelectToolbarMode::Hidden,
          .action = [setToolbarHidden] { setToolbarHidden(false); }},
         {.label = i18n::message("settings.skins.hidden.label"),
          .selected = toolbarMode == MusicSelectToolbarMode::Hidden,
          .action = [setToolbarHidden] { setToolbarHidden(true); }}}, true, 0));
    // Typed path (advanced fallback on every platform) because desktop has no
    // gate-less picker; empty keeps the bundled assets fallback. Resolution
    // happens live in MusicSelectScene.
    auto *soundSetRow = new View();
    soundSetRow->setFlexDirection(FlexDirection::Row);
    soundSetRow->setFlexWrap(YGWrapWrap);
    soundSetRow->setAlignItems(YGAlignCenter);
    soundSetRow->setGap(metrics.compact ? 8.0f : 10.0f);
    auto *soundSetLabel = makeText(i18n::message("settings.skins.sound_set_folder.label"), metrics.smallTextSize,
                                   app_theme::textSecondary(), TextView::LEFT,
                                   TextView::MIDDLE);
    soundSetLabel->setMinWidth(0.0f);
    soundSetLabel->setFlexShrink(1.0f);
    soundSetRow->addView(soundSetLabel);
    auto *soundSetInput =
        makeTextInput(metrics, std::max(260, metrics.cardsWidth / 2));
    soundSetInput->setEditingText(context.settings.skinSelectSoundSetPath);
    soundSetInput->onEditingFinished(
        [this, soundSetInput](const std::string &) {
          const auto &path = soundSetInput->getText();
          if (path == context.settings.skinSelectSoundSetPath) return;
          context.settings.skinSelectSoundSetPath = path;
          context.settings.skinSelectSoundSetBookmark.clear();
          lastLayoutWidth = -1;
          persistSettings();
        });
    soundSetRow->addView(soundSetInput);
    skinSelectSoundSetInput = soundSetInput;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR || TARGET_OS_ANDROID
    // The native folder picker is the primary affordance on iOS/Android (it is
    // also the only way to obtain the security-scoped bookmark / SAF tree URI
    // that lets the app re-access the folder after relaunch). It runs off the
    // main thread and the result is committed by applyPendingSoundSetFolderPick
    // on the next scene update.
    if (soundSetFolderPicker == nullptr) {
      soundSetFolderPicker =
          std::make_unique<chart_library_platform::SoundSetFolderPicker>();
    }
    soundSetRow->addView(makeGameplaySkinAction(
        metrics, i18n::message("settings.skins.pick.progress"), ordinaryActionsEnabled,
        [this]() {
          if (soundSetFolderPicker != nullptr) {
            soundSetFolderPicker->request();
          }
        },
        app_theme::cyan()));
#endif
    overview->addView(soundSetRow);
    auto *safetyRow = new View();
    safetyRow->setFlexDirection(FlexDirection::Column);
    safetyRow->setWidthPercent(100);
    safetyRow->setFlexWrap(YGWrapWrap);
    safetyRow->setAlignItems(YGAlignCenter);
    safetyRow->setGap(metrics.compact ? 8.0f : 10.0f);
    auto *safetyLabel = makeText(i18n::message("settings.skins.skin_safety.label"), metrics.smallTextSize,
                                 app_theme::textSecondary(), TextView::LEFT,
                                 TextView::MIDDLE);
    safetyLabel->setMinWidth(0.0f);
    safetyLabel->setFlexShrink(1.0f);
    safetyRow->addView(safetyLabel);
    auto *safetyDropdown = new ChoiceControlView(
         [this](const std::string &id) {
           gameplaySkinSafetyDropdownOpen = false;
           int value = static_cast<int>(skin::SkinSafetyLevel::Standard);
           const auto parsed = std::from_chars(id.data(), id.data() + id.size(),
                                               value);
           if (parsed.ec == std::errc{} &&
               parsed.ptr == id.data() + id.size() &&
               value >= static_cast<int>(skin::SkinSafetyLevel::Standard) &&
               value <= static_cast<int>(skin::SkinSafetyLevel::Unrestricted)) {
             return handleGameplaySkinActionResult(
                 gameplaySkinSettingsController->setSafetyLevel(
                     static_cast<skin::SkinSafetyLevel>(value)));
           }
           return false;
         }, overlayPortal, metrics.smallTextSize, metrics.actionButtonHeight);
    safetyDropdown->refresh(
        {.label = "",
         .selectedId = std::to_string(static_cast<int>(snapshot.safetyLevel)),
         .options = {{.id = "0", .label = safetyLevelLabel(skin::SkinSafetyLevel::Standard), .available = ordinaryActionsEnabled},
                     {.id = "1", .label = safetyLevelLabel(skin::SkinSafetyLevel::BeatorajaCompatibility), .available = ordinaryActionsEnabled},
                     {.id = "2", .label = safetyLevelLabel(skin::SkinSafetyLevel::Unrestricted), .available = ordinaryActionsEnabled}},
         .open = gameplaySkinSafetyDropdownOpen,
         .enabled = ordinaryActionsEnabled,
         .menuWidth = 0.0f});
    safetyRow->addView(safetyDropdown);
    overview->addView(safetyRow);
    column->addView(makeCard(metrics, i18n::message("settings.skins.skins.label"), i18n::message("settings.skins.availability_mode.label"),
                             overview, metrics.modeCardHeight,
                             metrics.cardsWidth));

    auto *imports = new View();
    imports->setFlexDirection(FlexDirection::Column);
    imports->setGap(static_cast<float>(metrics.cardGap));
    auto *importActions = new View();
    importActions->setFlexDirection(FlexDirection::Row);
    importActions->setFlexWrap(YGWrapWrap);
    importActions->setGap(metrics.compact ? 8.0f : 10.0f);
    importActions->addView(makeGameplaySkinAction(
        metrics, i18n::message("settings.skins.import_archive.label"), ordinaryActionsEnabled, [this]() {
          gameplaySkinReplaceConfirmationArmed = false;
          handleGameplaySkinActionResult(
              gameplaySkinSettingsController->beginArchiveImport());
        }));
    importActions->addView(makeGameplaySkinAction(
        metrics, i18n::message("settings.skins.add_folder.label"), ordinaryActionsEnabled, [this]() {
          gameplaySkinReplaceConfirmationArmed = false;
          handleGameplaySkinActionResult(
              gameplaySkinSettingsController->beginFolderImport());
        }));
    importActions->addView(makeGameplaySkinAction(
        metrics, i18n::message("settings.skins.rescan.label"), ordinaryActionsEnabled, [this]() {
          handleGameplaySkinActionResult(
              gameplaySkinSettingsController->requestRescan());
        }));
    if (actionAvailability.canCancel) {
      importActions->addView(makeGameplaySkinAction(
          metrics, i18n::message("settings.skins.cancel.label"), true,
          [this, rerender, prepared = snapshot.preparedName.has_value()]() {
            if (prepared) {
              gameplaySkinSettingsController->cancelPreparedImport();
              gameplaySkinReplaceConfirmationArmed = false;
              gameplaySkinUiMessage = {};
            } else {
              gameplaySkinSettingsController->cancelRescan();
            }
            rerender();
          },
          app_theme::coral()));
    }
    imports->addView(importActions);
    gameplaySkinStatusText = makeWrappedText(
        snapshot.state == skin::GameplaySkinSettingsState::Error
            ? std::string{} : snapshot.statusMessage,
        metrics.smallTextSize, app_theme::textSecondary());
    imports->addView(gameplaySkinStatusText);
    gameplaySkinUiMessageText = makeWrappedText(
        gameplaySkinUiMessage.resolve() != snapshot.statusMessage ? gameplaySkinUiMessage
                                                         : i18n::Text{},
        metrics.smallTextSize, app_theme::textSecondary());
    imports->addView(gameplaySkinUiMessageText);
    if (snapshot.hasPackageProgress) {
      imports->addView(makeWrappedText(
          skin::gameplaySkinPackageProgressDisplayText(snapshot.progress),
          metrics.smallTextSize, app_theme::cyan()));
    }
    if (snapshot.rescanProgress.phase != skin::SkinRescanProgressPhase::Idle &&
        snapshot.rescanProgress.phase !=
            skin::SkinRescanProgressPhase::Succeeded &&
        snapshot.rescanProgress.phase != skin::SkinRescanProgressPhase::Failed) {
      imports->addView(makeWrappedText(
          skin::gameplaySkinRescanProgressDisplayText(snapshot.rescanProgress),
          metrics.smallTextSize, app_theme::cyan()));
    }
    if (snapshot.preparedName) {
      auto *nameRow = new View();
      nameRow->setFlexDirection(FlexDirection::Row);
      nameRow->setFlexWrap(YGWrapWrap);
      nameRow->setGap(metrics.compact ? 8.0f : 10.0f);
      const bool collision = snapshot.collisionPackage.has_value();
      if (collision) {
        nameRow->addView(makeWrappedText(
            i18n::message("settings.skins.package.summary",
                          {{"prefix", i18n::message("settings.skins.existing_package.prefix")},
                           {"name", snapshot.collisionPackage->directoryName},
                           {"details", ""}}),
            metrics.bodyTextSize, app_theme::textSecondary()));
      }
      const i18n::Text installLabel =
          collision ? (gameplaySkinReplaceConfirmationArmed ? i18n::message("settings.skins.confirm_replace.label")
                                                            : i18n::message("settings.skins.replace_existing.label"))
                    : i18n::message("settings.skins.install.label");
      nameRow->addView(makeGameplaySkinAction(
          metrics, installLabel, actionAvailability.canInstallPrepared,
          [this, collision]() {
            if (collision && !gameplaySkinReplaceConfirmationArmed) {
              gameplaySkinReplaceConfirmationArmed = true;
              gameplaySkinUiMessage =
                  i18n::message("settings.skins.tap_confirm_replace_replace_installed_package.message");
              lastLayoutWidth = -1;
              return;
            }
            handleGameplaySkinActionResult(
                gameplaySkinSettingsController->confirmPreparedImport(
                    collision ? skin::PackageCollisionPolicy::Replace
                              : skin::PackageCollisionPolicy::Reject));
            gameplaySkinReplaceConfirmationArmed = false;
          },
          app_theme::lime()));
      imports->addView(nameRow);
    }
    column->addView(makeCard(metrics, i18n::message("settings.skins.install.label"),
                             i18n::message("settings.skins.import_zip_unpacked_folder.message"), imports,
                             metrics.modeCardHeight, metrics.cardsWidth));

    const auto managementRows = skin::gameplaySkinManagementEntries(snapshot);
    if (!managementRows.empty()) {
      auto *management = new View();
      management->setFlexDirection(FlexDirection::Column);
      management->setGap(metrics.compact ? 10.0f : 12.0f);
      for (const auto *row : managementRows) {
        auto *entryBody = new View();
        entryBody->setFlexDirection(FlexDirection::Column);
        entryBody->setGap(metrics.compact ? 6.0f : 8.0f);
        const std::string title = row->metadata.displayName.empty()
                                      ? row->entry.packageRelativePath
                                      : row->metadata.displayName;
        entryBody->addView(makeWrappedText(
            i18n::message("settings.skins.validation.summary",
                          {{"title", title}, {"validation", validationLabel(row->validation)}}),
            metrics.bodyTextSize, app_theme::coral()));
        entryBody->addView(makeWrappedText(
            i18n::message("settings.skins.package.entry",
                          {{"prefix", i18n::message("settings.skins.package.prefix")},
                           {"package", row->entry.package.directoryName},
                           {"entry", row->entry.packageRelativePath}}),
            metrics.smallTextSize, app_theme::textMuted()));
        for (const auto &diagnostic : row->diagnostics) {
          entryBody->addView(makeWrappedText(diagnosticPresentation(diagnostic),
                                             metrics.smallTextSize,
                                             app_theme::textSecondary()));
        }
        auto *actions = new View();
        actions->setFlexDirection(FlexDirection::Row);
        actions->setFlexWrap(YGWrapWrap);
        actions->setGap(metrics.compact ? 8.0f : 10.0f);
        actions->addView(makeGameplaySkinAction(
            metrics, i18n::message("settings.skins.revalidate.label"), ordinaryActionsEnabled,
            [this, entry = row->entry]() {
              handleGameplaySkinActionResult(
                  gameplaySkinSettingsController->requestRevalidation(entry));
            }));
        const bool confirmingRemoval =
            gameplaySkinRemovalConfirmationKey == row->entry.package.collisionKey;
        actions->addView(makeGameplaySkinAction(
            metrics, confirmingRemoval ? i18n::message("settings.skins.confirm_remove.label") : i18n::message("settings.skins.remove.label"),
            ordinaryActionsEnabled,
            [this, package = row->entry.package, confirmingRemoval]() {
              if (!confirmingRemoval) {
                gameplaySkinRemovalConfirmationKey = package.collisionKey;
                gameplaySkinUiMessage =
                    i18n::message("settings.skins.tap_confirm_remove_uninstall_package.message");
                lastLayoutWidth = -1;
                return;
              }
              handleGameplaySkinActionResult(
                  gameplaySkinSettingsController->requestRemoval(package));
              gameplaySkinRemovalConfirmationKey.clear();
            },
            app_theme::coral()));
        entryBody->addView(actions);
        management->addView(entryBody);
      }
      column->addView(makeCard(
          metrics, i18n::message("settings.skins.unavailable_installed_skins.label"),
          i18n::message("settings.skins.review_validation_details_then_revalidate_remove_entry.message"),
          management, metrics.modeCardHeight, metrics.cardsWidth));
    }

    if (snapshot.entries.empty()) {
      auto *empty = new View();
      empty->setFlexDirection(FlexDirection::Column);
      empty->setGap(static_cast<float>(metrics.cardGap));
      empty->addView(makeWrappedText(i18n::message("settings.skins.no_installed_skins_found.message"),
                                     metrics.bodyTextSize,
                                     app_theme::textSecondary()));
      column->addView(makeCard(metrics, i18n::message("settings.skins.installed_skins.label"), i18n::message("settings.skins.catalog.label"), empty,
                               metrics.modeCardHeight, metrics.cardsWidth));
    }

    if (!snapshot.history.empty()) {
      auto *history = new View();
      history->setFlexDirection(FlexDirection::Column);
      history->setGap(static_cast<float>(metrics.cardGap));
      for (const auto &record : snapshot.history) {
        auto recordText = i18n::message("settings.skins.history.record",
            {{"serial", std::to_string(record.recordSerial)},
             {"path", record.entry.packageRelativePath},
             {"revision", record.revisionDigest},
             {"configuration", record.configurationDigest},
             {"diagnostic", diagnosticPresentation(record.diagnostic)}});
        if (record.luaLine) {
          recordText = i18n::message("settings.skins.history.lua_line",
              {{"record", recordText}, {"line", std::to_string(*record.luaLine)}});
        }
        if (record.frameSerial) {
          recordText = i18n::message("settings.skins.history.frame",
              {{"record", recordText}, {"frame", std::to_string(*record.frameSerial)}});
        }
        history->addView(makeWrappedText(recordText, metrics.smallTextSize,
                                         app_theme::textSecondary()));
      }
      column->addView(makeCard(metrics, i18n::message("settings.skins.diagnostic_history.label"), i18n::message("settings.skins.recent_records.label"),
                               history, metrics.modeCardHeight,
                               metrics.cardsWidth));
    }
    return column;
  }

  gameplaySkinStatusText = makeWrappedText(
      snapshot.state == skin::GameplaySkinSettingsState::Error ? snapshot.statusMessage : std::string{},
      metrics.smallTextSize, app_theme::coral());
  column->addView(gameplaySkinStatusText);
  gameplaySkinUiMessageText = makeWrappedText(gameplaySkinUiMessage,
      metrics.smallTextSize, app_theme::textSecondary());
  column->addView(gameplaySkinUiMessageText);

  const auto traits = skin::gameplaySkinSettingsTargets();
  if (!std::ranges::any_of(traits, [this](const auto &trait) {
        return trait.skinType == gameplaySkinActiveTraitSkinType;
      })) {
    gameplaySkinActiveTraitSkinType = traits.front().skinType;
  }

  auto *traitWorkspace = new View();
  traitWorkspace->setFlexDirection(FlexDirection::Row);
  const int traitCatalogGap = metrics.compact ? 16 : 28;
  traitWorkspace->setGap(static_cast<float>(traitCatalogGap));
  traitWorkspace->setAlignItems(YGAlignStretch);
  const int traitTabWidth = metrics.compact ? 96 : 124;
  auto *traitTabs = new View();
  traitTabs->setFlexDirection(FlexDirection::Column);
  traitTabs->setGap(metrics.compact ? 8.0f : 10.0f);
  traitTabs->setWidth(static_cast<float>(traitTabWidth));
  traitTabs->setFlexShrink(0.0f);
  for (const auto &trait : traits) {
    const bool active = trait.skinType == gameplaySkinActiveTraitSkinType;
    auto *tab = makeControlButton(traitTabWidth, metrics.actionButtonHeight,
        makeText(std::string(trait.label), metrics.smallTextSize,
                 app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE));
    tab_button::style(tab, active, true);
    tab->setOnClickListener([this, skinType = trait.skinType]() {
      if (gameplaySkinActiveTraitSkinType == skinType) {
        return;
      }
      gameplaySkinActiveTraitSkinType = skinType;
      pendingSectionAction.clear();
      skinDetailsVisible = false;
      settingsScrollResetRequested = true;
      gameplaySkinSettingsController->setActiveTarget(skinType);
      gameplaySkinTraitDropdownOpen = false;
      gameplaySkinConfigurationDropdownOpenKey.clear();
      lastLayoutWidth = -1;
    });
    traitTabs->addView(tab);
  }
  traitWorkspace->addView(traitTabs);

  auto *traitPanel = new View();
  traitPanel->setFlexDirection(FlexDirection::Column);
  traitPanel->setGap(metrics.compact ? 10.0f : 12.0f);
  traitPanel->setFlex(1.0f);
  traitPanel->setMinWidth(0.0f);
  const auto activeTrait = std::ranges::find_if(
      traits, [this](const auto &trait) {
        return trait.skinType == gameplaySkinActiveTraitSkinType;
      });
  const std::string traitLabel = std::string(activeTrait->label);
  traitPanel->addView(makeWrappedText(
      traitLabel, metrics.bodyTextSize,
      app_theme::textPrimary()));

  const auto selection = skin::gameplaySkinSelectionForTarget(snapshot, *activeTrait);
  const auto &selectableRows = selection.entries;
  const auto *selectedRow = selection.selectedRow;
  const bool followsOriginal = selection.followsOriginal;
  auto *skinDropdown = buildGameplaySkinSelectionDropdown(
      metrics, activeTrait->skinType, selection, ordinaryActionsEnabled,
      static_cast<float>(std::max(220, metrics.cardsWidth - traitTabWidth -
                                         traitCatalogGap - metrics.cardPadding * 2)));
  auto *skinDropdownRow = new View();
  skinDropdownRow->setFlexDirection(FlexDirection::Row);
  skinDropdownRow->setFlexWrap(YGWrapWrap);
  skinDropdownRow->setAlignItems(YGAlignCenter);
  skinDropdownRow->setGap(metrics.compact ? 8.0f : 10.0f);
  auto *skinDropdownLabel =
      makeText(i18n::message("settings.skins.skin.label"), metrics.smallTextSize, app_theme::textSecondary(),
               TextView::LEFT, TextView::MIDDLE);
  skinDropdownLabel->setMinWidth(0.0f);
  skinDropdownLabel->setFlexShrink(1.0f);
  skinDropdownRow->addView(skinDropdownLabel);
  skinDropdownRow->addView(skinDropdown);
  traitPanel->addView(skinDropdownRow);
  if (activeTrait->skinType == -5 || activeTrait->skinType == -7) {
    appendScratchlessModeSettings(traitPanel, metrics, activeTrait->skinType,
                                 ordinaryActionsEnabled);
  }
  if (selection.hasSelectedEntry && selectedRow == nullptr) {
    traitPanel->addView(makeWrappedText(
        i18n::message("settings.skins.selection.missing_skin_notice"),
        metrics.smallTextSize, app_theme::coral()));
  } else if (selectableRows.empty()) {
    traitPanel->addView(makeWrappedText(
        i18n::message("settings.skins.selection.no_validated_skin_notice",
                     {{"type", traitLabel}}),
        metrics.smallTextSize, app_theme::textSecondary()));
  }

  if (followsOriginal && selection.hasSelectedEntry) {
    traitPanel->addView(makeWrappedText(
        i18n::message("settings.skins.follow_original.description",
            {{"mode", gameplaySkinActiveTraitSkinType == -5 ? "5K1S" : "7K1S"}}),
        metrics.smallTextSize, app_theme::textSecondary()));
  } else if (selectedRow != nullptr) {
    const auto &row = *selectedRow;
    auto *entryBody = new View();
    entryBody->setFlexDirection(FlexDirection::Column);
    entryBody->setGap(metrics.compact ? 10.0f : 12.0f);
    const std::string title = row.metadata.displayName.empty()
                                  ? row.entry.packageRelativePath
                                  : row.metadata.displayName;
    entryBody->addView(makeWrappedText(
        i18n::message("settings.skins.validation.summary",
                      {{"title", title}, {"validation", validationLabel(row.validation)}}),
        metrics.bodyTextSize,
        row.validation == skin::SkinValidationDisposition::SelectableGameplay
            ? app_theme::lime()
            : app_theme::textSecondary()));
    entryBody->addView(makeWrappedText(i18n::message("settings.clarity.mode_scope",
        {{"skin", title}, {"mode", traitLabel},
         {"layout", orientationLabel(context.settings.activePresentationOrientation())}}),
        metrics.smallTextSize, app_theme::textSecondary()));
    for (const auto &diagnostic : row.diagnostics) {
      entryBody->addView(makeWrappedText(diagnosticPresentation(diagnostic),
                                         metrics.smallTextSize,
                                         app_theme::textSecondary()));
    }

    appendGameplaySkinTimingSettings(entryBody, metrics, row, ordinaryActionsEnabled);
    appendGameplaySkinCatalogSettings(entryBody, metrics, row, ordinaryActionsEnabled);
    appendGameplaySkinViewportSettings(entryBody, metrics, row, ordinaryActionsEnabled);

    if (activeTrait->kind == skin::SkinTargetKind::Gameplay)
      appendAppearanceShortcut(entryBody, metrics, AppearancePage::Overlays);
    entryBody->addView(makeGameplaySkinAction(metrics, i18n::message("settings.clarity.details"), true, [this] {
      skinDetailsVisible = !skinDetailsVisible;
      lastLayoutWidth = -1;
    }));
    if (skinDetailsVisible) {
      std::string metadata;
      if (!row.metadata.author.empty()) {
        metadata += " • " + row.metadata.author;
      }
      if (row.metadata.authoredWidth > 0 && row.metadata.authoredHeight > 0) {
        metadata += " • " + std::to_string(row.metadata.authoredWidth) + "×" +
                    std::to_string(row.metadata.authoredHeight);
      }
      entryBody->addView(makeWrappedText(
          i18n::message("settings.skins.package.summary",
                        {{"prefix", i18n::message("settings.skins.package.prefix")},
                         {"name", row.entry.package.directoryName},
                         {"details", metadata}}), metrics.smallTextSize,
                                         app_theme::textMuted()));
      gameplaySkinConfigurationDigestText = makeWrappedText(
          i18n::message("settings.skins.revision.summary",
                        {{"prefix", i18n::message("settings.skins.revision.prefix")},
                         {"revision", row.revisionDigest},
                         {"configuration", row.configurationDigest}}),
          metrics.smallTextSize, app_theme::textMuted());
      entryBody->addView(gameplaySkinConfigurationDigestText);
      auto *actions = new View();
      actions->setFlexDirection(FlexDirection::Row);
      actions->setFlexWrap(YGWrapWrap);
      actions->setGap(metrics.compact ? 8.0f : 10.0f);
      actions->addView(makeGameplaySkinAction(
          metrics, i18n::message("settings.skins.revalidate.label"), ordinaryActionsEnabled,
          [this, entry = row.entry]() {
            handleGameplaySkinActionResult(
                gameplaySkinSettingsController->requestRevalidation(entry));
          }));
      const bool confirmingRemoval =
          gameplaySkinRemovalConfirmationKey == row.entry.package.collisionKey;
      actions->addView(makeGameplaySkinAction(
          metrics, confirmingRemoval ? i18n::message("settings.skins.confirm_remove.label") : i18n::message("settings.skins.remove.label"),
          ordinaryActionsEnabled,
          [this, package = row.entry.package, confirmingRemoval]() {
            if (!confirmingRemoval) {
              gameplaySkinRemovalConfirmationKey = package.collisionKey;
              gameplaySkinUiMessage =
                  i18n::message("settings.skins.tap_confirm_remove_uninstall_package.message");
              lastLayoutWidth = -1;
              return;
            }
            handleGameplaySkinActionResult(
                gameplaySkinSettingsController->requestRemoval(package));
            gameplaySkinRemovalConfirmationKey.clear();
          },
          app_theme::coral()));
      entryBody->addView(actions);
    }
    traitPanel->addView(entryBody);
  } else if (!selection.hasSelectedEntry &&
             activeTrait->kind == skin::SkinTargetKind::Gameplay) {
    builtInSkinFallbackMode = activeTrait->skinType == -5 || activeTrait->skinType == -7
        ? activeTrait->skinType : activeTrait->keyMode;
    appendAppearanceShortcut(traitPanel, metrics, AppearancePage::BuiltIn);
    appendAppearanceShortcut(traitPanel, metrics, AppearancePage::Overlays);
  }

  traitWorkspace->addView(traitPanel);
  column->addView(makeCard(metrics, i18n::message("settings.skins.skin_traits.label"),
                           i18n::message("settings.skins.choose_screen_then_skin_settings.message"),
                           traitWorkspace, metrics.modeCardHeight,
                           metrics.cardsWidth));

  return column;
}

void SettingsScene::buildGameplaySkinSafetyOverlay(
    const LayoutMetrics &metrics) {
  if (activeTab != SettingsTab::GameplaySkins ||
      gameplaySkinSettingsController == nullptr ||
      !gameplaySkinSettingsController->snapshot().pendingSafetyLevel) {
    return;
  }

  gameplaySkinSafetyOverlayRoot = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  gameplaySkinSafetyOverlayRoot->setPositionType(YGPositionTypeAbsolute);
  gameplaySkinSafetyOverlayRoot->setPosition(Edge::Left, 0);
  gameplaySkinSafetyOverlayRoot->setPosition(Edge::Top, 0);
  gameplaySkinSafetyOverlayRoot->setZIndex(1050);
  gameplaySkinSafetyOverlayRoot->setFlexDirection(FlexDirection::Column);
  gameplaySkinSafetyOverlayRoot->setAlignItems(YGAlignCenter);
  gameplaySkinSafetyOverlayRoot->setJustifyContent(YGJustifyCenter);
  gameplaySkinSafetyOverlayRoot->setThemedBackgroundColor(app_theme::scrim);

  auto *panel = new View();
  panel->setWidth(static_cast<float>(std::min(
      metrics.compact ? 620 : 760, std::max(280, metrics.contentWidth - 32))));
  panel->setFlexDirection(FlexDirection::Column);
  panel->setAlignItems(YGAlignStretch);
  panel->setGap(metrics.compact ? 14.0F : 18.0F);
  panel->setPadding(Edge::All, static_cast<float>(metrics.cardPadding));
  panel->setThemedBackgroundColor(app_theme::panelStrong);
  panel->setCornerRadius(app_theme::panelRadius());
  panel->setThemedBorderColor(app_theme::hairline);
  panel->setBorderWidth(1);
  panel->addView(makeHeading(i18n::message("settings.skins.enable_unrestricted_skins.label"), metrics.sectionTitleSize));
  panel->addView(makeWrappedText(
      i18n::message("settings.skins.safeguards.disabled_warning"),
      metrics.bodyTextSize, app_theme::amber()));

  auto *actions = new View();
  actions->setFlexDirection(FlexDirection::Row);
  actions->setFlexWrap(YGWrapWrap);
  actions->setGap(metrics.compact ? 10.0F : 14.0F);
  actions->setJustifyContent(YGJustifyCenter);
  auto *cancel = makeControlButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.skins.cancel.label"), metrics.bodyTextSize + 2, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE));
  cancel->setOnClickListener([this]() {
    gameplaySkinSettingsController->cancelSafetyLevelChange();
    lastLayoutWidth = -1;
  });
  cancel->setDefaultFocus();
  cancel->setBackAction();
  actions->addView(cancel);
  auto *enable = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.skins.enable_unrestricted.label"), metrics.bodyTextSize + 2,
               app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE),
      app_theme::coral());
  enable->setOnClickListener([this]() {
    handleGameplaySkinActionResult(
        gameplaySkinSettingsController->confirmSafetyLevelChange());
    lastLayoutWidth = -1;
  });
  actions->addView(enable);
  panel->addView(actions);
  gameplaySkinSafetyOverlayRoot->addView(panel);
  rootLayout->addView(gameplaySkinSafetyOverlayRoot);
}

#endif
