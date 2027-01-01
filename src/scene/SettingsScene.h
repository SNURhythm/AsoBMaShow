#pragma once
#include "../settings/AppearanceSections.h"
#include "SettingsSearch.h"
#include "../i18n/Localization.h"

#include "../repositories/ChartRepository.h"
#include "../ir/IrSettingsPresentation.h"
#include "../PlatformDocumentHandoff.h"
#include "ProfileSettingsController.h"
#include "ProfileArchiveWorker.h"
#include "SettingsAudioVideoModel.h"
#include "SettingsCacheMaintenance.h"
#include "SettingsLibraryTask.h"
#include "SettingsPreviewPlayback.h"
#include "OffsetCalibration.h"
#include "SettingsPreviewChart.h"
#include "../view/ColorPickerPopup.h"
#include "../view/AppTheme.h"
#include "SettingsPreviewAutoPlay.h"
#include "SettingsSceneProfileEditorState.h"
#include "Scene.h"
#include "SceneReturnTarget.h"
#include "../skin/LuaGameplaySkinFeature.h"
#include "play/Judge.h"
#include "play/GameplaySimulation.h"
#include "play/PlayfieldVisualState.h"
#include <cstdint>
#include <array>
#include <stop_token>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

class View;
class TextView;
class TextInputBox;
class Button;
class ScrollView;
class DropdownView;
class ChoiceControlView;
class OverlayPortal;
class BMSRenderer;
class PlayfieldPresentation;
class PlayfieldProjection;
struct PlayfieldProjectionResult;
namespace audio { struct Volumes; }
namespace gameplay { class RealtimeTouchInputRouter; }
struct GameplayGaugeRules;
class RhythmInputHandler;
struct PlayfieldChartVisualModel;
struct PlayfieldVisualState;
class PlayfieldVisualStateStore;
class PlayfieldPresentationEventFanout;
class DropdownView;
class InputCaptureController;

namespace settings_scene {
struct LayoutMetrics;
}

enum class SettingsProfileDocumentHandoffKind { None, Import, Export };

namespace bms_parser {
class Chart;
class Note;
} // namespace bms_parser

namespace chart_library_platform {
class SoundSetFolderPicker;
} // namespace chart_library_platform

#include "../input/IRhythmControl.h"
#include "../input/InputTypes.h"
#include "SettingsSceneInputRebuild.h"
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "GameplaySkinSettingsController.h"
#include "GameplaySkinSettingsPresentation.h"
namespace skin { struct GameplaySkinSelection; }
#endif

enum class SettingsDestination { Profile, Ir };

class SettingsScene : public Scene, public IRhythmControl {
public:
  bool usesResponsiveMenuCanvas() const override { return true; }
  bool usesImprovedFramePacing() const override { return previewActive; }
  bool controlNavigationEnabled() const override {
    return !previewActive && (!inputCaptureAction ||
        (inputConflictOverlayRoot && inputConflictOverlayRoot->getVisible()));
  }
  bool needsContinuousPresentation() const override;
  explicit SettingsScene(
      ApplicationContext &context,
      SettingsDestination destination = SettingsDestination::Profile,
      SceneReturnTarget returnTarget =
          SceneReturnTarget::Registered("MainMenu"));
  ~SettingsScene() override;

  void onInputQueueOverflow() override;
  bool canPrepareForStorageMaintenance(std::string &error) override;
  void init() override;
  void update(float dt) override;
  void onLanguageChanged() override;
  void onPresentationOrientationWillChange() override;
  void onPresentationOrientationChanged() override;
  bool renderViewBeforeScene(const View *) const override { return !previewActive; }
  void renderScene() override;
  void cleanupScene() override;
  EventHandleResult handleEvents(SDL_Event &event) override;
  [[nodiscard]] std::int64_t chatteringWindowMicros() const override;
  bms_parser::Note *pressLaneAt(int lane, std::int64_t timestampMicros) override;
  bms_parser::Note *releaseLaneAt(int lane, std::int64_t timestampMicros, bool backSpin = false) override;
  bms_parser::Note *pressLane(int lane, double inputDelay = 0) override;
  bms_parser::Note *pressLane(int mainLane, int compensateLane,
                              double inputDelay = 0) override;
  bms_parser::Note *releaseLane(int lane, double inputDelay = 0,
                                bool isBackSpin = false) override;

private:
  std::map<std::string, color_picker::Hsv> appearanceColorPickers;
  std::unique_ptr<ColorPickerPopup> appearanceColorPopup;
  std::string appearanceColorPopupId;
  std::function<void(std::uint32_t)> appearanceColorApply;
  std::function<void(PlayfieldPresentationConfig &)> appearanceColorPreview;
  std::map<int, std::set<int>> builtInNoteLanes;
  int builtInNoteType = 0;
  enum class AppearancePage { Skin, BuiltIn, Overlays, Manage };
  AppearancePage appearancePage = AppearancePage::Skin;
  bool skinDetailsVisible = false;
  std::string settingsSearchQuery;
  std::string_view pendingSettingsSearchLabel;
  bool settingsSearchOpen = false;
  bool settingsScrollResetRequested = false;
  std::string pendingSectionAction;
  bool pendingSectionCopy = false;
  enum class BuiltInSkinTab { Lane, Notes, Effects, Hud };
  BuiltInSkinTab builtInSkinTab = BuiltInSkinTab::Lane;
  int builtInSkinFallbackMode = 7;
  Judgement keybombEditingJudgement = PGreat;
  std::string builtInNoteDropdown;
  void appendAppearanceColorPicker(View *body, const settings_scene::LayoutMetrics &metrics,
                                   const std::string &id, std::uint32_t color,
                                   std::vector<ColorPickerPopup::Sample> samples,
                                   std::function<void(std::uint32_t)> apply,
                                   std::function<void(std::uint32_t)> preview);
  void closeAppearanceColorPopup();
  void syncAppearanceColorPopup();
  void appendBuiltInNoteControls(View *body, const settings_scene::LayoutMetrics &metrics, int keyMode);
  void appendBuiltInMeasureLineControls(View *body, const settings_scene::LayoutMetrics &metrics, int keyMode);
  void appendBuiltInLaneOpacityControls(View *body, const settings_scene::LayoutMetrics &metrics, int keyMode);
  void appendBuiltInLanePercentControl(View *body, const settings_scene::LayoutMetrics &metrics,
      int keyMode, const i18n::Text &label, int built_in_lane::Style::*property,
      const i18n::Text &resetLabel);
  void appendKeybombColorControls(View *body, const settings_scene::LayoutMetrics &metrics, int keyMode, Judgement judgement);
  void appendBuiltInJudgeLineControls(View *body, const settings_scene::LayoutMetrics &metrics, int keyMode);
  SceneReturnTarget returnTarget_;
  enum class SettingsTab {
    Profile,
    Timing,
    Background,
    Lane,
    Input,
    General,
    Legal,
    Audio,
    Display,
    DifficultyTables,
    BmsLibrary,
    GameplaySkins,
    Ir,
  };

  bool selectSettingsTab(SettingsTab tab);
  void openSettingsSearchResult(settings_search::Result result);
  void revealSettingsSearchResult();
  void appendSettingsSearch(View *body, const settings_scene::LayoutMetrics &metrics);
  void appendAppearanceNavigation(View *body, const settings_scene::LayoutMetrics &metrics);
  void appendAppearanceShortcut(View *body, const settings_scene::LayoutMetrics &metrics, AppearancePage page);
  i18n::Text orientationLabel(AppSettings::PresentationOrientation orientation) const;
  i18n::Text appearanceScope(int mode, bool shared, const i18n::Text &skinName) const;
  void appendSectionActions(View *body, const settings_scene::LayoutMetrics &metrics,
      const std::string &key, const i18n::Text &section, const i18n::Text &scope,
      bool enabled, std::function<void(bool)> apply, bool allowCopy = true);
  void appendBuiltInSectionActions(View *body, const settings_scene::LayoutMetrics &metrics,
      settings_edit::AppearanceSection section, int mode, const i18n::Text &label);
  void appendSharedOverlaySettings(View *body, const settings_scene::LayoutMetrics &metrics);
  View *rootLayout = nullptr;
  OverlayPortal *overlayPortal = nullptr;
  TextInputBox *offsetInput = nullptr;
  TextView *summaryOffsetValueText = nullptr;
  TextInputBox *visualOffsetInput = nullptr;
  TextView *summaryVisualOffsetValueText = nullptr;
  TextInputBox *visibleTimeInput = nullptr;
  TextView *summaryVisibleTimeValueText = nullptr;
  TextView *summaryKeysoundValueText = nullptr;
  TextView *summaryBgaValueText = nullptr;
  TextView *summaryBgaBrightnessValueText = nullptr;
  TextView *summaryBgaBlurValueText = nullptr;
  TextView *summaryBgaDisplayValueText = nullptr;
  TextView *summaryLaneAngleValueText = nullptr;
  TextView *summaryLaneLengthValueText = nullptr;
  TextView *summaryLaneBeamLengthValueText = nullptr;
  TextView *summaryNoteStartPositionValueText = nullptr;
  TextView *summaryPreviewPlayAreaWidthValueText = nullptr;
  TextView *summaryJudgementIndicatorYValueText = nullptr;
  TextView *summaryJudgementIndicatorWidthValueText = nullptr;
  TextView *summaryJudgementIndicatorRangeValueText = nullptr;
  TextView *summaryJudgementCounterPositionValueText = nullptr;
  TextView *summaryJudgementTimingFastSlowValueText = nullptr;
  TextView *summaryJudgementTimingMillisecondsValueText = nullptr;
  TextView *summaryGaugeBarPositionValueText = nullptr;
  TextView *summaryNotePriorityValueText = nullptr;
  TextView *summaryUiThemeValueText = nullptr;
  TextView *visibleTimeModeText = nullptr;
  TextView *keysoundModeText = nullptr;
  TextView *prepMetronomeModeText = nullptr;
  TextInputBox *prepMetronomeMaxDurationInput = nullptr;
  TextView *ipadGestureReminderModeText = nullptr;
  TextView *startLaneIndicatorsModeText = nullptr;
  TextView *showInvisibleNotesModeText = nullptr;
  TextView *markProcessedNotesModeText = nullptr;
  TextView *touchVisualizationModeText = nullptr;
  TextView *hispeedAutoAdjustModeText = nullptr;
  TextView *archiveChartPreviewModeText = nullptr;
  TextView *findBmsSkipUnarchivingModeText = nullptr;
  TextView *notePriorityModeText = nullptr;
  TextView *judgementIndicatorRenderModeText = nullptr;
  TextView *judgementTimingFastSlowCriteriaText = nullptr;
  TextView *judgementTimingMillisecondsCriteriaText = nullptr;
  TextView *judgementCounterPositionText = nullptr;
  TextView *gaugeBarPositionText = nullptr;
  TextView *bgaModeText = nullptr;
  TextView *bgaDisplayModeText = nullptr;
  TextView *uiThemeModeText = nullptr;
  TextView *archiveCacheCleanupButtonText = nullptr;
  TextView *archiveCacheCleanupStatusText = nullptr;
  TextView *profileTabText = nullptr;
  TextView *profileStatusText = nullptr;
  TextInputBox *profileCreateNameInput = nullptr;
  Button *visibleTimeModeButton = nullptr;
  Button *keysoundModeButton = nullptr;
  Button *prepMetronomeModeButton = nullptr;
  Button *startLaneIndicatorsModeButton = nullptr;
  Button *showInvisibleNotesModeButton = nullptr;
  Button *markProcessedNotesModeButton = nullptr;
  Button *ipadGestureReminderModeButton = nullptr;
  Button *touchVisualizationModeButton = nullptr;
  Button *hispeedAutoAdjustModeButton = nullptr;
  Button *archiveChartPreviewModeButton = nullptr;
  Button *findBmsSkipUnarchivingModeButton = nullptr;
  Button *notePriorityModeButton = nullptr;
  Button *judgementIndicatorRenderModeButton = nullptr;
  Button *judgementTimingFastSlowCriteriaButton = nullptr;
  Button *judgementTimingMillisecondsCriteriaButton = nullptr;
  Button *judgementCounterPositionButton = nullptr;
  Button *gaugeBarPositionButton = nullptr;
  Button *bgaModeButton = nullptr;
  Button *uiThemeModeButton = nullptr;
  Button *archiveCacheCleanupButton = nullptr;
  Button *profileTabButton = nullptr;
  Button *timingTabButton = nullptr;
  Button *backgroundTabButton = nullptr;
  Button *laneTabButton = nullptr;
  Button *inputTabButton = nullptr;
  Button *generalTabButton = nullptr;
  Button *legalTabButton = nullptr;
  Button *audioTabButton = nullptr;
  Button *displayTabButton = nullptr;
  Button *difficultyTablesTabButton = nullptr;
  Button *bmsLibraryTabButton = nullptr;
  Button *gameplaySkinsTabButton = nullptr;
  Button *irTabButton = nullptr;
  TextView *timingTabText = nullptr;
  TextView *backgroundTabText = nullptr;
  TextView *laneTabText = nullptr;
  TextView *inputTabText = nullptr;
  TextView *generalTabText = nullptr;
  TextView *legalTabText = nullptr;
  TextView *audioTabText = nullptr;
  TextView *displayTabText = nullptr;
  TextView *difficultyTablesTabText = nullptr;
  TextView *bmsLibraryTabText = nullptr;
  TextView *gameplaySkinsTabText = nullptr;
  TextView *irTabText = nullptr;
  TextView *irPendingCountText = nullptr;
  TextView *irAwaitingCountText = nullptr;
  TextView *irBlockedCountText = nullptr;
  TextView *irFailedCountText = nullptr;
  TextView *irStatusText = nullptr;
  TextInputBox *irServerOriginInput = nullptr;
  TextInputBox *irApiKeyInput = nullptr;
  TextInputBox *bgaBrightnessInput = nullptr;
  TextInputBox *bgaBlurInput = nullptr;
  TextInputBox *noteStartPositionInput = nullptr;
  TextInputBox *tableUrlInput = nullptr;
  TextView *difficultyTableStatusText = nullptr;
  TextView *chartFolderStatusText = nullptr;
  View *difficultyTableImportModalRoot = nullptr;
  View *difficultyTableImportProgressFill = nullptr;
  TextView *difficultyTableImportTitleText = nullptr;
  TextView *difficultyTableImportStatusText = nullptr;
  TextView *difficultyTableImportTableText = nullptr;
  TextView *difficultyTableImportProgressText = nullptr;
  Button *difficultyTableImportCloseButton = nullptr;
  DropdownView *audioDeviceDropdown = nullptr;
  DropdownView *audioSampleRateDropdown = nullptr;
  DropdownView *audioBufferDropdown = nullptr;
  ChoiceControlView *displayModeDropdown = nullptr;
  DropdownView *displayIndexDropdown = nullptr;
  DropdownView *displayResolutionDropdown = nullptr;
  ChoiceControlView *displayVsyncDropdown = nullptr;
  DropdownView *displayFrameCapDropdown = nullptr;
  DropdownView *displayAntiAliasingDropdown = nullptr;
  using VolumeMember = float audio::Volumes::*;
  struct VolumeInput {
    TextInputBox *input;
    VolumeMember member;
  };
  std::vector<VolumeInput> volumeInputs;
  TextView *audioEffectiveText = nullptr;
  std::optional<audio::RuntimeState> displayedAudioState;
  TextView *audioStatusText = nullptr;
  TextView *displayStatusText = nullptr;
  Button *audioVideoSaveRetry = nullptr;
  View *displayPreviewOverlayRoot = nullptr;
  TextView *displayPreviewCountdownText = nullptr;
  TextView *displayPreviewStatusText = nullptr;
  Button *displayPreviewKeepButton = nullptr;
  ScrollView *scrollView = nullptr;
  ScrollView *tabRailScrollView = nullptr;
  float lastTabRailScrollOffset = 0.0F;
  ChoiceControlView *inputPlayerDropdown = nullptr;
  DropdownView *inputKeyModeDropdown = nullptr;
  DropdownView *inputDeviceDropdown = nullptr;
  TextView *inputMonitorText = nullptr;
  TextView *inputCaptureStateText = nullptr;
  TextView *inputErrorText = nullptr;
  View *inputConflictOverlayRoot = nullptr;
  View *inputVirtualControllerEditorOverlayRoot = nullptr;
  std::unique_ptr<InputCaptureController> inputCaptureController;
  InputProfileReplacementNotifier::Registration
      inputProfileReplacementRegistration;
  int inputSelectedPlayer = 1;
  int inputSelectedKeyMode = 7;
  std::string inputSelectedDeviceId;
  bool inputPlayerDropdownOpen = false;
  bool inputKeyModeDropdownOpen = false;
  bool inputDeviceDropdownOpen = false;
  std::optional<input::LogicalAction> inputCaptureAction;
  std::string inputGyroscopeSettingsError;
  std::string inputVirtualControllerSettingsError;
  std::string inputPlayfieldTouchSettingsError;
  bool inputVirtualControllerEditorVisible = false;
  int inputVirtualControllerEditMode = 1;
  int inputVirtualControllerSelectedControl = 0;
  settings_scene::InputSettingsRebuildGate inputViewRebuildGate;
  std::string inputLastViewSignature;
  settings_scene::CalibrationChartOptions calibrationChartOptions;
  bool calibrationActive = false;
  bool calibrationMeasuring = false;
  bool calibrationDisplay = false;
  bool calibrationMuted = false;
  bool calibrationNotesHidden = false;
  bool calibrationFeedbackHidden = false;
  bool calibrationLogicalJudgementLine = false;
  bool calibrationAudioRunning = false;
  bool calibrationSavedAutoPlay = false;
  bool calibrationSavedRandomTiming = false;
  audio::PlaybackRate calibrationSavedRate;
  int calibrationAudioOffsetMs = 0;
  int calibrationVisualOffsetMs = 0;
  settings_scene::OffsetCalibration calibrationSamples;
  std::string calibrationError;
  TextView *calibrationStatusText = nullptr;
  TextView *calibrationValueText = nullptr;
  TextView *calibrationSummaryText = nullptr;
  bool calibrationScrollSettings = false;
  std::optional<std::int64_t> previewEventSteadyMicros;
  void startCalibration();
  void finishCalibration(bool apply);
  void startCalibrationAudio();
  void stopCalibrationAudio();
  void updateCalibration();
  void recordCalibrationTap(long long rawTimeMicros, long long noteTimeMicros);
  void playCalibrationKeysound();
  void buildCalibrationPanel(View *panel, const settings_scene::LayoutMetrics &metrics,
                             View *selectionRow, float contentWidth);
  void refreshCalibrationText();
  long long previewInputTimeMicros(double inputDelay) const;
  bool previewActive = false;
  bool lastLaidOutPreviewActive = false;
  int lastLaidOutPreviewPanelPage = 0;
  float lastLayoutScrollOffset = 0.0F;
  bool previewPanelFolded = false;
  bool previewPanelOnLeft = false;
  int previewPanelPage = 0;
  int previewKeyMode = 7;
  bool previewRendererDirty = false;
  std::string previewError;
  std::string previewSkinConfigurationKey;
  DropdownView *previewKeyModeDropdown = nullptr;
  bool previewKeyModeDropdownOpen = false;
  std::stop_source previewSkinStop;
  std::array<double, 4> previewSkinBounds{};
  std::unique_ptr<gameplay::RealtimeTouchInputRouter> previewTouchRouter;
  std::uint64_t previewTouchLayoutRevision = 0;
  std::optional<SDL_FingerID> previewLaneCoverFinger;
  bool previewLaneCoverMouse = false;
  bool previewLaneCoverChanged = false;
  float previewLaneCoverGrabOffset = 0;
  std::unique_ptr<bms_parser::Chart> previewChart;
  std::unique_ptr<PlayfieldChartVisualModel> previewChartVisualModel;
  std::unique_ptr<PlayfieldVisualStateStore> previewVisualStateStore;
  built_in_notes::SharedModeStyles previewNoteStyles;
  judgement_indicator::SharedColorization previewIndicatorColors;
  std::unique_ptr<PlayfieldVisualState> previewCapturedVisualState;
  std::unique_ptr<GameplayGaugeRules> previewGaugeRules;
  std::unique_ptr<gameplay::GameplayDefinition> previewDefinition;
  std::unique_ptr<gameplay::GameplaySimulation> previewSimulation;
  std::vector<bms_parser::Note *> previewGameplayNotes;
  std::vector<ChartVisualId> previewVisualIds;
  std::uint64_t previewNoteRevision = 0;
  std::uint64_t previewFrameSerial = 0;
  std::unique_ptr<IGameplayBgaSubmitter> previewBga;
  std::unique_ptr<PlayfieldPresentation> previewPresentation;
  std::unique_ptr<PlayfieldProjection> previewProjection;
  BMSRenderer *previewRenderer = nullptr;
  std::unique_ptr<PlayfieldPresentationEventFanout> previewPresentationEvents;
  std::unique_ptr<RhythmInputHandler> previewInputHandler;
  long long previewElapsedMicros = 0;
  bool previewPaused = false;
  bool previewAutoPlay = false;
  bool previewRandomTiming = false;
  std::mt19937 previewAutoPlayRandom{std::random_device{}()};
  std::vector<settings_scene::PreviewAutoPlayEvent> previewAutoPlayEvents;
  std::size_t previewAutoPlayNextEvent = 0;
  settings_scene::PreviewEndAnimation previewEndAnimation;
  int previewCombo = 0;
  int previewScore = 0;
  int previewComboBreak = 0;
  int previewMaximumCombo = 0;
  int previewPassedNotes = 0;
  std::map<Judgement, PlayfieldJudgementFastSlowCount> previewJudgeFastSlowCount;
  std::map<Judgement, int> previewJudgeCount;
  SettingsTab activeTab = SettingsTab::Profile;
  std::vector<DifficultyTableInfo> difficultyTables;
  std::vector<ChartEntry> chartEntries;
  SettingsLibraryTask libraryTask;
  SettingsCacheMaintenance archiveCacheMaintenance;
  ProfileArchiveWorker profileArchiveWorker;
  std::unique_ptr<ProfileSettingsController> profileController;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  std::unique_ptr<skin::GameplaySkinSettingsController>
      gameplaySkinSettingsController;
  std::string gameplaySkinSettingsProfileId;
  player_settings::PresentationOrientation gameplaySkinSettingsOrientation = player_settings::PresentationOrientation::Landscape;
  std::string gameplaySkinSettingsLayoutKey;
  i18n::Text gameplaySkinUiMessage;
  int gameplaySkinActiveTraitSkinType = 0;
  bool gameplaySkinTraitDropdownOpen = false;
  bool gameplaySkinSafetyDropdownOpen = false;
  std::string gameplaySkinConfigurationDropdownOpenKey;
  bool gameplaySkinReplaceConfirmationArmed = false;
  std::string gameplaySkinRemovalConfirmationKey;
  bool gameplaySkinControlsBuiltDisabled = false;
  TextView *gameplaySkinStatusText = nullptr;
  TextView *gameplaySkinUiMessageText = nullptr;
  TextInputBox *skinSelectSoundSetInput = nullptr;
  std::unique_ptr<chart_library_platform::SoundSetFolderPicker>
      soundSetFolderPicker;
  TextView *gameplaySkinConfigurationDigestText = nullptr;
  View *gameplaySkinSafetyOverlayRoot = nullptr;
  View *gameplaySkinBusyOverlayRoot = nullptr;
  skin::GameplaySkinOperationModalState gameplaySkinOperationModal;
  TextView *gameplaySkinBusyOverlayTitleText = nullptr;
  TextView *gameplaySkinBusyOverlayStatusText = nullptr;
  ScrollView *gameplaySkinBusyOverlayStatusScroll = nullptr;
  TextView *gameplaySkinBusyOverlayActionText = nullptr;
  Button *gameplaySkinBusyOverlayCancelButton = nullptr;
#endif
  platform_document_handoff::PlatformDocumentHandoffOperation
      profileDocumentHandoff;
  SettingsProfileDocumentHandoffKind profileDocumentHandoffKind =
      SettingsProfileDocumentHandoffKind::None;
  ProfileImportOptions pendingProfileImportOptions;
  std::optional<ProfileArchiveResult> preparedProfileExportResult;
  std::shared_ptr<void> profileExportSourceLifetime;
  std::filesystem::path profileExportStagingFile;
  std::uint64_t profileArchiveGeneration = 0;
  bool profileExportStagingSwept = false;
  std::jthread profileExportSweep;
  std::string profileCreateNameText;
  settings_scene::ProfileInlineEditorState profileInlineEditor;
  i18n::Text difficultyTableStatusMessage;
  SDL_Color difficultyTableStatusColor = app_theme::sdl(app_theme::textSecondary());
  i18n::Text chartFolderStatusMessage;
  SDL_Color chartFolderStatusColor = app_theme::sdl(app_theme::textSecondary());
  i18n::Text archiveCacheCleanupStatusMessage =
      i18n::message("settings.temporary_archive_cache_has_not_cleaned_yet.message");
  SDL_Color archiveCacheCleanupStatusColor = app_theme::sdl(app_theme::textSecondary());
  bool difficultyTableImportModalVisible = false;
  bool difficultyTableImportFinished = false;
  bool difficultyTableImportSucceeded = false;
  int difficultyTableImportCurrent = 0;
  int difficultyTableImportTotal = 0;
  std::string difficultyTableImportName;
  i18n::Text difficultyTableImportStatusMessage;
  std::string tableUrlText;
  std::unordered_map<std::string, bool> chartEntryICloudBackupExcluded;
  int pendingDeleteDifficultyTableId = 0;
  std::string pendingDeleteChartEntryPath;
  int lastLayoutWidth = -1;
  int lastLayoutHeight = -1;
  int lastSafeTop = -1;
  int lastSafeLeft = -1;
  int lastSafeBottom = -1;
  int lastSafeRight = -1;
  SettingsTab lastLaidOutTab = SettingsTab::Profile;
  std::string layoutEditProfile;
  bool layoutEditBluetooth = false;
  bool layoutEditMilliseconds = false;
  std::uint64_t observedLibraryRevision = 0;
  std::unique_ptr<SettingsAudioVideoSession> audioVideoSession;
  player_settings::AudioSettings audioDraft;
  player_settings::VideoSettings displayDraft;
  std::uint64_t displayRevision = 0;
  i18n::Text audioStatusMessage;
  i18n::Text displayStatusMessage;
  SDL_Color audioStatusColor = app_theme::sdl(app_theme::textSecondary());
  SDL_Color displayStatusColor = app_theme::sdl(app_theme::textSecondary());
  float audioVideoDropdownWidth = 0;
  bool audioDeviceDropdownOpen = false;
  bool audioSampleRateDropdownOpen = false;
  bool audioBufferDropdownOpen = false;
  bool displayModeDropdownOpen = false;
  bool displayIndexDropdownOpen = false;
  bool displayResolutionDropdownOpen = false;
  bool displayVsyncDropdownOpen = false;
  bool displayFrameCapDropdownOpen = false;
  bool displayAntiAliasingDropdownOpen = false;
  std::unique_ptr<ir::IrSettingsActionModel> irSettingsModel;
  std::optional<std::int64_t> irPendingDiscardRowId;
  bool irKeyEditorActive = false;
  bool irStatusIsError = false;
  i18n::Text irStatusMessage;

  void initView();
  void resetViewState();
  std::function<void()> captureLayoutEdit();
  void ensureLayoutUpToDate();
  void styleVisibilityButton(Button *button, TextView *text, bool visible);
  View *buildScratchLanePositionControl(const settings_scene::LayoutMetrics &metrics);
  View *buildJudgementFeedbackPositionControls(const settings_scene::LayoutMetrics &metrics,
                                              bool previewStyle = false);
  View *buildKeybombControls(const settings_scene::LayoutMetrics &metrics, int keyMode, bool previewStyle);
  View *buildJudgementFeedbackStyleControls(const settings_scene::LayoutMetrics &metrics,
                                              bool previewStyle = false);
  View *buildPreviewScrollControls(const settings_scene::LayoutMetrics &metrics);
  View *buildVisibleTimeControls(const settings_scene::LayoutMetrics &metrics,
                                 bool includeDescription,
                                 bool compactAdjustments);
  void buildPreviewLayout(const settings_scene::LayoutMetrics &metrics);
  View *buildTimingTab(const settings_scene::LayoutMetrics &metrics);
  View *buildProfileTab(const settings_scene::LayoutMetrics &metrics);
  View *buildBackgroundTab(const settings_scene::LayoutMetrics &metrics);
  View *buildLaneTab(const settings_scene::LayoutMetrics &metrics);
  View *buildInputTab(const settings_scene::LayoutMetrics &metrics);
  void buildInputConflictOverlay(
      const settings_scene::LayoutMetrics &metrics);
  void buildInputVirtualControllerEditorOverlay(
      const settings_scene::LayoutMetrics &metrics);
  std::string selectedLegalNotice = "asobmashow.txt";
  View *buildLegalTab(const settings_scene::LayoutMetrics &metrics);
  View *buildGeneralTab(const settings_scene::LayoutMetrics &metrics);
  View *buildAudioTab(const settings_scene::LayoutMetrics &metrics);
  View *buildDisplayTab(const settings_scene::LayoutMetrics &metrics);
  View *buildDifficultyTablesTab(const settings_scene::LayoutMetrics &metrics);
  View *buildStorageControls(const settings_scene::LayoutMetrics &metrics);
  View *buildBmsLibraryTab(const settings_scene::LayoutMetrics &metrics);
  View *buildGameplaySkinsTab(const settings_scene::LayoutMetrics &metrics);
  View *buildIrTab(const settings_scene::LayoutMetrics &metrics);
  void
  buildDifficultyTableImportModal(const settings_scene::LayoutMetrics &metrics);
  void buildDisplayPreviewOverlay(const settings_scene::LayoutMetrics &metrics);
  void startLanePreview();
  void stopLanePreview();
  bool previewSkinReloadReady() const;
  void ensurePreviewRenderer();
  void destroyPreviewRenderer();
  void syncPreviewPresentationConfiguration();
  void syncPreviewAuthority();
  void capturePreviewVisualState();
  PlayfieldProjectionResult projectPreviewFrame();
  void renderPreview();
  void syncPreviewTouchLayout();
  void refreshPreviewKeyModeDropdown();
  void ensurePreviewInputHandler();
  void destroyPreviewInputHandler();
  void ensureInputCaptureController();
  void updateInputSettingsState();
  void refreshInputMonitorText();
  void refreshInputDropdowns();
  void requestInputViewRebuild();
  void commitGyroscopeTurntableSetting(bool stepAngle, std::string_view text);
  void commitVirtualControllerSetting(int keyMode, input::VirtualControllerConfig config);
  void commitPlayfieldTouchSetting(int keyMode, input::PlayfieldTouchConfig config);
  std::string inputViewSignature() const;
  bool handlePreviewLaneCoverEvent(SDL_Event &event, bool capturedOnly = false);
  void cancelPreviewLaneCoverDrag();
  void forwardPreviewInputEvent(SDL_Event &event);
  void syncPreviewInputLayout();
  void resetPreviewHudSample();
  void advancePreviewPlayback(float dt);
  void advancePreviewSimulation();
  void consumePreviewTransactions(std::span<const gameplay::GameplayInputResult> transactions);
  void publishPreviewJudgement(const JudgeResult &judgeResult,
                               long long sourceSongTimeMicros, int lane = -1);
  void resetPreviewSimulation();
  void loadDifficultyTables();
  void loadChartEntries();
  void applyPendingDifficultyTableUpdates();
  void applyPendingArchiveCacheCleanupStatus();
  void refreshTablesIfLibraryChanged();
  void refreshDifficultyTableImportModal();
  void hideDifficultyTableImportModal();
  void addDifficultyTableFromUrl();
  void updateDifficultyTableFromSource(int tableId);
  void deleteDifficultyTable(int tableId);
  void setFindBmsDownloadEntry(const std::string &entryPathText);
  void deleteChartEntry(const std::string &entryPathText);
  void refreshChartLibrary();
  void refreshChartEntryBackupStatuses();
  void toggleChartEntryICloudBackup(const std::string &entryPathText);
  void measureTemporaryArchiveCache();
  void cleanupTemporaryArchiveCache();
  void refreshSettingsText(bool syncInputs = true);
  void refreshIrSettingsPresentation();
  void ensureProfileController();
  void appendJudgementIndicatorColorizationSettings(
      View *body, const settings_scene::LayoutMetrics &metrics);
  void appendJudgementIndicatorDimensionSettings(
      View *body, const settings_scene::LayoutMetrics &metrics);
  void appendSelectedSkinHudSettings(View *body,
                                     const settings_scene::LayoutMetrics &metrics,
                                     bool includeBuiltInOnlySettings);

  void appendNumericSetting(
      View *body, const settings_scene::LayoutMetrics &metrics, const i18n::Text &label,
      std::function<std::string()> read, const std::string &defaultValue,
      float step, int precision, std::function<void(const std::string &)> apply);
  void appendBuiltInLaneGeometryControls(
      View *body, const settings_scene::LayoutMetrics &metrics, int keyMode);
  void appendBuiltInBeamLengthControls(
      View *body, const settings_scene::LayoutMetrics &metrics);
  void appendBuiltInGameplayTraitSettings(
      View *body, const settings_scene::LayoutMetrics &metrics, int keyMode,
      bool followsOriginal = false);
  void appendBuiltInSkinFallbackSettings(
      View *column, const settings_scene::LayoutMetrics &metrics);
  void appendScratchlessModeSettings(
      View *body, const settings_scene::LayoutMetrics &metrics, int keyMode,
      bool enabled);
  void appendScratchlessFallbackSettings(
      View *column, const settings_scene::LayoutMetrics &metrics);

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  void ensureGameplaySkinSettingsController();
  void updateGameplaySkinSettingsController();
  void updateGameplaySkinSettingsLiveUi(
      const skin::GameplaySkinSettingsSnapshot &snapshot);
  void ensureGameplaySkinBusyOverlay(
      const skin::GameplaySkinSettingsSnapshot &snapshot);
  void applyPendingSoundSetFolderPick();
  [[nodiscard]] skin::ConfigOffset
  gameplaySkinOffsetForEntry(const skin::SkinEntryId &entry,
                             const std::string &name) const;
  [[nodiscard]] skin::ViewportSettings
  gameplaySkinViewportForEntry(const skin::SkinEntryId &entry) const;
  [[nodiscard]] bool gameplaySkinTraitsRuntimeAvailable() const noexcept;
  DropdownView *buildGameplaySkinSelectionDropdown(
      const settings_scene::LayoutMetrics &metrics, int skinType,
      const skin::GameplaySkinSelection &selection, bool ordinaryActionsEnabled,
      float menuWidth);
  void appendCustomSectionActions(View *body, const settings_scene::LayoutMetrics &metrics,
      const skin::GameplaySkinEntryRow &row, skin::EntrySettingsSection section,
      const i18n::Text &label, bool enabled);
  void appendGameplaySkinTimingSettings(
      View *body, const settings_scene::LayoutMetrics &metrics,
      const skin::GameplaySkinEntryRow &row, bool ordinaryActionsEnabled);
  void appendGameplaySkinCatalogSettings(
      View *body, const settings_scene::LayoutMetrics &metrics,
      const skin::GameplaySkinEntryRow &row, bool ordinaryActionsEnabled);
  void appendGameplaySkinViewportSettings(
      View *body, const settings_scene::LayoutMetrics &metrics,
      const skin::GameplaySkinEntryRow &row, bool ordinaryActionsEnabled);
  void buildGameplaySkinSafetyOverlay(
      const settings_scene::LayoutMetrics &metrics);
  bool handleGameplaySkinActionResult(skin::ControllerActionResult result);
#endif
  void applyPendingProfileArchiveCompletion();
  void applyPendingProfileDocumentHandoff();
  bool startProfileArchiveTask(ProfileArchiveTask task,
                               std::optional<PlatformDocumentHandoffResult>
                                   temporaryDocument = std::nullopt);
  void startProfileImportDocumentPicker(const ProfileImportOptions &options,
                                        bool confirmedOverwrite = false);
  void startProfileExportPreparation(std::string_view profileId);
  void stopProfileArchiveWork();
  void activateProfile(std::string_view profileId);
  void invalidateProfileLayout();
  bool persistSettings();
  Button *makeAudioVideoSaveRetry(const settings_scene::LayoutMetrics &metrics);
  void syncAudioVideoSaveRetry();
  void ensureAudioVideoSession();
  void resetDisplayDraft();
  void syncDisplayGeometry();
  bool refreshConnectedDisplays();
  void refreshAudioVideoControls(bool syncInputs = true);
  void refreshAudioDiagnostics(bool force = false);
  void showAudioDiagnostics(const AudioControlModel &audioModel, const audio::RuntimeState &state);
  display::Capabilities displayTabCapabilities();
  void updateDisplayPreviewUi();
  void applyAudioStreamDraft();
  void applyDisplayDraft();
  void settleDisplayPreview(const display::ApplyResult &result);
  void keepDisplayPreview();
  void revertDisplayPreview();
  void cancelDisplayPreviewForTabExit();
  void setAudioStatus(const i18n::Text &message, const SDL_Color &color);
  void setDisplayStatus(const i18n::Text &message, const SDL_Color &color);
  void syncVolumeInputText(bool force = false);
  void commitVolumeInput(VolumeMember member, std::optional<int> percent);
  bool playSettingsTestSound();
  void syncOffsetInputText(bool force = false);
  void syncVisualOffsetInputText(bool force = false);
  void syncVisibleTimeInputText(bool force = false);
  void syncBgaBrightnessInputText(bool force = false);
  void syncBgaBlurInputText(bool force = false);
  void syncNoteStartPositionInputText(bool force = false);
  void commitOffsetInput();
  void commitVisualOffsetInput();
  void commitVisibleTimeInput();
  void commitBgaBrightnessInput();
  void commitBgaBlurInput();
  void commitNoteStartPositionInput();
};
