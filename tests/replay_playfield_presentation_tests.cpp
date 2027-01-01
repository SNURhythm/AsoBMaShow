#include "scene/play/ReplayPlayfieldPresentation.h"
#include "scene/play/ReplayVideoGameplayPreflight.h"
#include "CourseConstraintUtils.h"
#include "PreparationPlan.h"
#include "ReplayAutoPlay.h"
#include "ReplayGhostUtils.h"
#include "ResultPresentationUtils.h"
#include "skin/beatoraja/GameplaySkinValidator.h"
#include "skin/package/SkinPackageCatalog.h"
#include "skin/package/SkinPathPolicy.h"
#include "video/RendererAccessCoordinator.h"
#include "view/View.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string_view>
#include <thread>
#include <vector>

namespace rendering {
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0F;
float heightScale = 1.0F;
float ui_scale_x = 1.0F;
float ui_scale_y = 1.0F;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
Camera *main_camera = nullptr;
Camera game_camera{main_view};
void updateUIScale(int renderWidth, int renderHeight) {
  render_width = renderWidth;
  render_height = renderHeight;
}
} // namespace rendering

namespace {

int failures = 0;
namespace fs = std::filesystem;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

class TestBga final : public IGameplayBgaSubmitter {
public:
  PreparedGameplayBgaFrame prepareVisualFrameAt(
      std::uint64_t, std::int64_t, const GameplayBgaMissState &miss) override {
    ++prepareCalls;
    lastMissState = miss;
    if (throwOnPrepare) {
      throw std::runtime_error("selected skin BGA preparation failure");
    }
    return {};
  }
  BgaPreflightResult preflight(const PreparedGameplayBgaFrame &,
                               std::span<const BgaDrawTarget>) override {
    ++preflightCalls;
    return {.ready = true};
  }
  void commitPrepared(const PreparedGameplayBgaFrame &) noexcept override {
    ++commitCalls;
  }
  void submitPrepared(const PreparedGameplayBgaFrame &,
                      const BgaDrawTarget &) noexcept override {
    ++submitCalls;
  }
  void finalizePrepared(const PreparedGameplayBgaFrame &) noexcept override {
    ++finalizeCalls;
  }
  void submitFullscreen(const PreparedGameplayBgaFrame &) noexcept override {
    ++fullscreenCalls;
  }

  bool throwOnPrepare = false;
  int prepareCalls = 0;
  int preflightCalls = 0;
  int commitCalls = 0;
  int submitCalls = 0;
  int finalizeCalls = 0;
  int fullscreenCalls = 0;
  GameplayBgaMissState lastMissState;
};

class TempDirectory final {
public:
  TempDirectory() {
    static std::atomic_uint64_t serial{0};
    root_ = fs::temp_directory_path() /
            ("asobmashow-replay-presentation-" +
             std::to_string(
                 std::chrono::steady_clock::now().time_since_epoch().count()) +
             "-" + std::to_string(++serial));
    fs::create_directories(root_);
  }
  ~TempDirectory() {
    std::error_code ignored;
    fs::remove_all(root_, ignored);
  }
  [[nodiscard]] const fs::path &root() const noexcept { return root_; }

private:
  fs::path root_;
};

class FactoryTextureDevice final : public skin::SkinTextureDevice {
public:
  FactoryTextureDevice() : owner_(std::this_thread::get_id()) {}
  bgfx::TextureHandle create(const image_decode::DecodedImageData &) override {
    return bgfx::TextureHandle{nextHandle_++};
  }
  void destroy(bgfx::TextureHandle) noexcept override {}
  [[nodiscard]] bool ownsCurrentThread() const noexcept override {
    return std::this_thread::get_id() == owner_;
  }

private:
  std::thread::id owner_;
  std::uint16_t nextHandle_ = 1;
};

skin::SkinEntryId fixtureEntry() {
  const auto package = skin::normalizePackageId("ReplayAdapterSkin");
  expect(package.package.has_value(), "replay adapter fixture package is valid");
  if (!package.package) {
    std::abort();
  }
  const auto entry =
      skin::normalizeEntryPath(*package.package, "skin/main.luaskin");
  expect(entry.entry.has_value(), "replay adapter fixture entry is valid");
  if (!entry.entry) {
    std::abort();
  }
  return *entry.entry;
}

struct SelectedSkinFixture final {
  TempDirectory temp;
  skin::SkinStorageRoots roots{.visiblePackages = temp.root() / "visible",
                               .privateRevisions = temp.root() / "revisions",
                               .privateCatalog = temp.root() / "catalog",
                               .profileOverlays = temp.root() / "overlays"};
  skin::SkinPackageCatalog catalog{temp.root() / "catalog"};
  skin::SkinDiagnosticHistory history{catalog};
  skin::SkinResourcePreparationService resources;
  std::shared_ptr<skin::SkinLiveResourceCounters> counters =
      std::make_shared<skin::SkinLiveResourceCounters>();
  std::shared_ptr<FactoryTextureDevice> textureDevice =
      std::make_shared<FactoryTextureDevice>();
  skin::SkinConfigurationWriteQueue writes;
  skin::SkinEntryId entry = fixtureEntry();
  skin::SkinProfileId profile =
      *skin::makeSkinProfileId("77777777-7777-4777-8777-777777777777");
  std::optional<skin::SkinRevisionLease> lease;
  skin::SkinValidationResult validation;
  std::shared_ptr<int> receivedInitialStateCount = std::make_shared<int>(0);
  std::shared_ptr<int> receivedInitialProjectionCount =
      std::make_shared<int>(0);
  std::shared_ptr<int> receivedTouchCount = std::make_shared<int>(0);
  std::shared_ptr<std::optional<PlayfieldVisualState>> receivedInitialState =
      std::make_shared<std::optional<PlayfieldVisualState>>();
  std::shared_ptr<std::optional<PlayfieldProjectionResult>>
      receivedInitialProjection =
          std::make_shared<std::optional<PlayfieldProjectionResult>>();
  std::shared_ptr<std::optional<skin::UiLogicalRect>> receivedSafeUiBounds =
      std::make_shared<std::optional<skin::UiLogicalRect>>();
  std::shared_ptr<std::function<void()>> createObserver =
      std::make_shared<std::function<void()>>();

  SelectedSkinFixture() {
    fs::create_directories(roots.visiblePackages);
    const fs::path packageRoot = roots.visiblePackages / entry.package.directoryName;
    fs::create_directories(packageRoot / "skin");
    std::ofstream(packageRoot / "skin/main.luaskin")
        << "return { type = 0, w = 1280, h = 720, finishmargin = 701, "
           "fadeout = 702 }\n";
    lease = skin::SkinRevisionLease::fromLiveSource(
        {.package = entry.package, .lowercaseSha256 = std::string(64, 'c')},
        packageRoot);
    expect(lease.has_value(), "selected replay fixture acquires live revision");
    if (!lease) {
      return;
    }
    skin::GameplaySkinValidator validator(resources);
    validation = validator.validate(lease->readView(), entry, nullptr, {});
    expect(validation.reconciledSettings.has_value() &&
               !validation.configurationDigest.empty(),
           "selected replay fixture validates the skin");
  }

  [[nodiscard]] GameplaySkinSessionServices services() {
    auto activation =
        std::make_shared<std::optional<skin::ValidatedSkinActivation>>(
            skin::ValidatedSkinActivation{
                .revision = std::move(*lease),
                .entry = entry,
                .reconciledSettings = *validation.reconciledSettings,
                .configurationDigest = validation.configurationDigest});
    return {.acquire = [activation, profile = profile](int) mutable {
              if (!activation->has_value()) {
                return skin::GameplaySkinAcquisition{
                    .disposition = skin::GameplaySkinAcquisitionDisposition::Failed,
                    .failure = skin::GameplaySkinAcquisitionFailure{
                        .diagnostic = {.code = "skin.test.activation_reused",
                                       .message = "activation was reused",
                                       .severity = skin::DiagnosticSeverity::Error}}};
              }
              skin::GameplaySkinAcquisition result;
              result.disposition = skin::GameplaySkinAcquisitionDisposition::Ready;
              result.request = skin::GameplaySkinActivationRequest{
                  .sessionSerial = 71,
                  .profileId = profile,
                  .activation = std::move(**activation),
                  .viewport = {}};
              activation->reset();
              return result;
            },
            .storageRoots = &roots,
            .resourcePreparation = &resources,
            .liveResourceCounters = counters,
            .configurationWrites = &writes,
            .diagnosticHistory = &history,
            .createSessionForTesting =
                [textureDevice = textureDevice,
                 initialStateCount = receivedInitialStateCount,
                 initialProjectionCount = receivedInitialProjectionCount,
                 touchCount = receivedTouchCount,
                 initialState = receivedInitialState,
                 initialProjection = receivedInitialProjection,
                 safeUiBounds = receivedSafeUiBounds,
                 createObserver = createObserver](
                    skin::ValidatedSkinActivation activation,
                    skin::PlaySkinSessionContext context) {
                  if (*createObserver) {
                    (*createObserver)();
                  }
                  if (context.initialState != nullptr) {
                    ++*initialStateCount;
                    *touchCount = static_cast<int>(context.initialState->touches.size());
                    *initialState = *context.initialState;
                  }
                  if (context.initialProjection != nullptr) {
                    ++*initialProjectionCount;
                    *initialProjection = *context.initialProjection;
                  }
                  *safeUiBounds = context.safeUiBounds;
                  context.textureDevice = textureDevice;
                  return skin::PlaySkinSession::create(std::move(activation),
                                                       std::move(context));
                }};
  }
};

ReplayPlayfieldPresentationCreateInfo
createInfo(bms_parser::Chart &chart, const AppSettings &settings,
           const PlayfieldPresentationConfig &configuration, TestBga &bga) {
  return {.chart = chart,
          .timingWindows = {},
          .configuration = configuration,
          .settings = settings,
          .playback = {},
          .bga = bga,
          .skinServices = {.acquire = [](int) {
            return skin::GameplaySkinAcquisition{
                .disposition = skin::GameplaySkinAcquisitionDisposition::BuiltIn};
          }},
          .skinInput = {},
          .recordFailure = {}};
}

void addLongNotePair(bms_parser::Chart &chart,
                     bms_parser::LongNoteType type, int lane,
                     long long headTimeMicros, long long tailTimeMicros) {
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *headTimeline = new bms_parser::TimeLine(8, false);
  headTimeline->Timing = headTimeMicros;
  auto *tailTimeline = new bms_parser::TimeLine(8, false);
  tailTimeline->Timing = tailTimeMicros;
  measure->TimeLines.push_back(headTimeline);
  measure->TimeLines.push_back(tailTimeline);
  auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
  auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(lane, head);
  tailTimeline->SetNote(lane, tail);
}

void configureTestGameplayCamera(int renderWidth, int renderHeight) {
  constexpr float cameraDepth = 2.1F;
  constexpr float laneLookAtY = AppSettings::kDefaultLaneLength * 0.25F;
  const float laneAngle = bx::toRad(AppSettings::kDefaultLaneAngleDegrees);
  const float uiScale = static_cast<float>(renderWidth) /
                        static_cast<float>(rendering::design_width);
  rendering::window_width = rendering::design_width;
  rendering::window_height = static_cast<int>(renderHeight / uiScale);
  rendering::render_width = renderWidth;
  rendering::render_height = renderHeight;
  rendering::ui_view_width = renderWidth;
  rendering::ui_view_height = renderHeight;
  rendering::game_camera.edit()
      .setPosition({4.0F, laneLookAtY - std::tan(laneAngle) * cameraDepth,
                    -cameraDepth})
      .setLookAt({4.0F, laneLookAtY, 0.0F})
      .setAspectRatio(static_cast<float>(rendering::window_width) /
                      static_cast<float>(rendering::window_height))
      .setNearClip(rendering::near_clip)
      .setFarClip(rendering::far_clip)
      .setViewRect(0, 0, static_cast<std::uint16_t>(renderWidth),
                   static_cast<std::uint16_t>(renderHeight))
      .commit();
}

void testModelReplayGhostsRetainRawLanesAndTimelinePositions() {
  PlayfieldChartVisualModel model;
  model.laneOrder = {4, 1};
  model.timelines = {
      {.id = 1,
       .timeMicros = 1'000,
       .scrollPosition = 1.0,
       .retainedForProjection = true},
      {.id = 2,
       .timeMicros = 2'000,
       .scrollPosition = 2.5,
       .retainedForProjection = true},
      {.id = 3,
       .timeMicros = 3'000,
       .scrollPosition = 4.0,
       .retainedForProjection = false},
  };
  ReplayData replay;
  replay.events = {
      {.action = ReplayEventAction::Press,
       .lane = 4,
       .noteTimeMicros = 1'000,
       .judgeTimeMicros = 2'000,
       .judgement = Great},
      {.action = ReplayEventAction::Press,
       .lane = 9,
       .noteTimeMicros = 1'000,
       .judgeTimeMicros = 2'000,
       .judgement = Great},
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 1'500,
       .judgeTimeMicros = 2'000,
       .judgement = Great},
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 3'000,
       .judgeTimeMicros = 3'000,
       .judgement = Great},
  };

  const auto ghosts = replay_ghost::buildReplayGhostEvents(replay, model);
  expect(ghosts.size() == 1 && ghosts.front().lane == 4 &&
             ghosts.front().noteTimeMicros == 1'000 &&
             ghosts.front().judgeScrollPosition == 2.5,
         "model-backed replay ghosts retain raw lanes and timeline positions");
}

void testReplayGhostVisibleScrollRangeSharesBuiltInOrdering() {
  const std::array events{
      ReplayGhostEvent{.lane = 1, .judgeScrollPosition = -3.0},
      ReplayGhostEvent{.lane = 2, .judgeScrollPosition = 0.5},
      ReplayGhostEvent{.lane = 3, .judgeScrollPosition = 1.25},
      ReplayGhostEvent{.lane = 4, .judgeScrollPosition = 3.0},
  };
  const auto visible = replay_ghost::visibleEventsInScrollRange(
      events, 0.0, 1.5);
  expect(visible.size() == 2 && visible[0].lane == 2 &&
             visible[1].lane == 3,
         "replay ghost range returns only scroll-visible sorted events");
}

void testExportPixelSizesMapToLogicalGameplayBounds() {
  const auto default4k =
      replay_video_export::replayGameplayLogicalUiBounds(3840, 2160);
  expect(default4k.x == 0.0 && default4k.y == 0.0 &&
             default4k.width == 1920.0 && default4k.height == 1080.0,
         "default 4K export uses the 1920x1080 logical gameplay viewport");
  const auto portrait =
      replay_video_export::replayGameplayLogicalUiBounds(2160, 3840);
  expect(portrait.width == 1080.0 && portrait.height == 1920.0,
         "portrait export uses the same logical bounds as live rendering");
  const auto wide4k =
      replay_video_export::replayGameplayLogicalUiBounds(3840, 1600);
  expect(wide4k.x == 0.0 && wide4k.y == 0.0 && wide4k.width == 1920.0 &&
             wide4k.height == 800.0,
         "non-16:9 export preserves logical aspect ratio at design width");
}

void testReplayExportConfigPreservesGameplayPresentationSettings() {
  AppSettings settings;
  settings.visibleTimeDurationMilliseconds = 1'001;
  settings.gameplayHispeed = 1.75F;
  settings.hispeedFixMode = AppSettings::HiSpeedFixMode::Off;
  settings.visibleTimeUseMilliseconds = true;
  settings.notesDisplayTimingMilliseconds = -37;
  settings.presentation().laneBeamLengthPercent = 71;
  settings.presentation().noteStartPositionPercent = 40;
  settings.showInvisibleNotes = true;
  settings.showPastNotes = true;
  settings.audioVideo.audio.masterVolume = 0.25F;
  settings.audioVideo.audio.keysoundVolume = 0.5F;
  settings.audioVideo.audio.bgmVolume = 0.75F;
  settings.bgaEnabled = false;
  settings.hispeedAutoAdjust = true;
  settings.markProcessedNotes = true;
  settings.customJudge = true;
  settings.showJudgeArea = true;
  settings.notesDisplayTimingAutoAdjust = true;
  settings.autoSaveReplay = {1, 2, 3, 4};
  settings.guideSoundEffects = true;
  settings.extraNoteDepth = 2;
  settings.mineMode = 3;
  settings.scrollMode = 4;
  settings.longNoteModifierMode = 5;
  settings.sevenToNinePattern = 6;
  settings.sevenToNineType = 7;
  settings.constantScroll = true;
  settings.constantFadeInMilliseconds = 456;
  settings.presentation().judgementIndicatorEnabled = false;
  settings.presentation().judgementIndicatorY = 0.25F;
  settings.presentation().judgementIndicatorWidthScale = 0.75F;
  settings.presentation().judgementIndicatorLineThicknessPercent = 75;
  settings.presentation().judgementIndicatorEventHeightPercent = 150;
  settings.presentation().judgementIndicatorEventThicknessPercent = 250;
  settings.presentation().judgementIndicatorColorization.mode =
      judgement_indicator::ColorizationMode::PerRange;
  settings.presentation().judgementIndicatorColorization.ranges = {{-25, 70, {true, 0x123456U}}};
  settings.presentation().judgementIndicatorColorization.outerRange = {true, 0x654321U};
  settings.presentation().judgementIndicatorRenderMode =
      AppSettings::JudgementIndicatorRenderMode::Hud2D;
  settings.presentation().judgementIndicatorRangeMilliseconds = 123;
  settings.presentation().scratchLaneOnRight = true;
  settings.presentation().keybombs[7][PGreat] = {false, 175, 35};
  settings.presentation().keybombs[7][Poor] = {true, 70, 20};
  settings.presentation().judgementTextY = 0.6F;
  settings.presentation().judgementTimingY = 0.4F;
  settings.presentation().pacemakerDiffY = 0.2F;
  settings.presentation().pacemakerDiffSizePercent = 350;
  settings.presentation().pacemakerDiffBold = false;
  settings.presentation().judgementTextSizePercent = 150;
  settings.presentation().judgementTextBold = true;
  settings.presentation().judgementTimingSizePercent = 75;
  settings.presentation().judgementTimingBold = true;
  settings.presentation().judgementCounterEnabled = false;
  settings.presentation().judgementCounterPosition = AppSettings::JudgementCounterPosition::Top;
  settings.presentation().judgementTimingFastSlowCriteria =
      AppSettings::JudgementTimingDisplayCriteria::Off;
  settings.presentation().judgementTimingMillisecondsCriteria =
      AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow;
  settings.presentation().gaugeBarPosition = AppSettings::GaugeBarPosition::Left;
  settings.notePriorityMode = AppSettings::NotePriorityMode::Duration;

  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 120.0;
  auto *measure = new bms_parser::Measure;
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Bpm = 120.0;
  timeline->SetNote(0, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(timeline);
  chart.Measures.push_back(measure);

  const auto configuration =
      replay_video_export::replayGameplayPresentationConfig(
          settings, 9.5F, chart, false, false);
  settings.presentation().keybombs[14][PGreat] = {true, 250, 80, 0x123456};
  auto otherChart = bms_parser::Chart{};
  otherChart.Meta.KeyMode = 14;
  const auto otherModeConfiguration =
      replay_video_export::replayGameplayPresentationConfig(
          settings, 9.5F, otherChart, false, false);
  expect(otherModeConfiguration.keybombs[PGreat] == keybomb::Style{true, 250, 80, 0x123456},
         "replay exports use keybomb appearance for the exported chart mode");
  expect(configuration.keybombs[PGreat] == keybomb::Style{false, 175, 35} &&
             configuration.keybombs[Poor] == keybomb::Style{true, 70, 20},
         "replay exports preserve the configured per-judgement keybomb appearance");
  expect(configuration.visibleTimeDurationMilliseconds == 1'001 &&
             configuration.configuredHispeed &&
             *configuration.configuredHispeed == 1.75F &&
             configuration.visibleTimeUseMilliseconds &&
             configuration.notesDisplayTimingMilliseconds == -37 &&
             configuration.hispeedFixMode == AppSettings::HiSpeedFixMode::Off &&
             configuration.playAreaWidth == 9.5F &&
             configuration.laneBeamLengthPercent == 71 &&
             configuration.noteStartPositionPercent == 40 &&
             configuration.showInvisibleNotes &&
             configuration.showPastNotes &&
             configuration.masterVolume == 0.25F &&
             configuration.keysoundVolume == 0.5F &&
             configuration.bgmVolume == 0.75F &&
             !configuration.bgaEnabled &&
             configuration.hispeedAutoAdjust &&
             configuration.markProcessedNotes &&
             configuration.customJudge &&
             configuration.showJudgeArea &&
             configuration.notesDisplayTimingAutoAdjust &&
             configuration.autoSaveReplay == std::array<int, 4>{1, 2, 3, 4} &&
             configuration.guideSoundEffects &&
             configuration.extraNoteDepth == 2 &&
             configuration.mineMode == 3 &&
             configuration.scrollMode == 4 &&
             configuration.longNoteModifierMode == 5 &&
             configuration.sevenToNinePattern == 6 &&
             configuration.sevenToNineType == 7 &&
             configuration.constantScroll &&
             configuration.constantFadeInMilliseconds == 456 &&
             !configuration.judgementIndicatorEnabled &&
             configuration.judgementIndicatorY == 0.25F &&
             configuration.judgementIndicatorWidthScale == 0.75F &&
             configuration.judgementIndicatorLineThicknessPercent == 75 &&
             configuration.judgementIndicatorEventHeightPercent == 150 &&
             configuration.judgementIndicatorEventThicknessPercent == 250 &&
             configuration.judgementIndicatorColorization &&
             *configuration.judgementIndicatorColorization ==
                 settings.presentation().judgementIndicatorColorization &&
             configuration.judgementIndicatorHudMode &&
             configuration.judgementIndicatorRangeMilliseconds == 123 &&
             configuration.scratchLaneOnRight &&
             configuration.judgementTextY == 0.6F &&
             configuration.judgementTimingY == 0.4F &&
             configuration.pacemakerDiffY == 0.2F &&
             configuration.pacemakerDiffSizePercent == 350 &&
             !configuration.pacemakerDiffBold &&
             configuration.judgementTextSizePercent == 150 &&
             configuration.judgementTextBold == true &&
             configuration.judgementTimingSizePercent == 75 &&
             configuration.judgementTimingBold == true &&
             !configuration.judgementCounterEnabled &&
             configuration.judgementCounterPosition ==
                 AppSettings::JudgementCounterPosition::Top &&
             configuration.fastSlowCriteria ==
                 AppSettings::JudgementTimingDisplayCriteria::Off &&
             configuration.millisecondsCriteria ==
                 AppSettings::JudgementTimingDisplayCriteria::PGreatOrBelow &&
             configuration.gaugeBarPosition == AppSettings::GaugeBarPosition::Left &&
             configuration.judgeAlgorithmImageIndex == 1 &&
             !configuration.touchVisualizationEnabled &&
             !configuration.replayGhostRenderingEnabled,
         "replay export configuration retains all gameplay presentation settings");
}

void testReplayFrameAppliesConstantScrollWindowAndFade() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 120.0;
  auto *measure = new bms_parser::Measure;
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = 550'000;
  timeline->Bpm = 120.0;
  timeline->Scroll = 1.0;
  timeline->SetNote(0, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(timeline);
  chart.Measures.push_back(measure);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  configuration.constantScroll = true;
  configuration.visibleTimeDurationMilliseconds = 500;
  configuration.constantFadeInMilliseconds = 100;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "Constant replay presentation is created");
    return;
  }

  RenderContext context;
  (void)created.presentation->renderFrame(
      context, {.serial = 1, .visualTimeMicros = 0},
      {.noteDisplayTimeMicros = 0,
       .visibleScrollBefore = 10.0,
       .visibleScrollAfter = 10.0});
  const auto &projection = created.presentation->lastProjectionForTesting();
  expect(projection.notes.size() == 1 &&
             std::abs(projection.notes.front().opacity - 0.5) < 0.0001,
         "every replay frame applies Constant mode's duration and fade to "
         "the rendered projection");
}

void testScratchlessReplayPresentationPolicy() {
  configureTestGameplayCamera(1920, 1080);
  for (const int mode : {5, 7}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = mode;
    chart.Meta.Bpm = chart.Meta.MinBpm = chart.Meta.MaxBpm = 120;
    TestBga bga;
    AppSettings settings;
    for (const auto policy : {AppSettings::ScratchlessMode::Disabled,
                              AppSettings::ScratchlessMode::Enabled,
                              AppSettings::ScratchlessMode::SelectedTables}) {
      settings.scratchlessForKeyMode(mode).mode = policy;
      settings.scratchlessForKeyMode(mode == 5 ? 7 : 5).mode =
          policy == AppSettings::ScratchlessMode::Enabled
              ? AppSettings::ScratchlessMode::Disabled : AppSettings::ScratchlessMode::Enabled;
      const int expected = policy == AppSettings::ScratchlessMode::Enabled ? -mode : mode;
      const auto configuration = replay_video_export::replayGameplayPresentationConfig(
          settings, 9.5F, chart, false, false);
      expect(configuration.presentationKeyMode == expected &&
                 configuration.hideEmptyScratchLane == (expected < 0),
             "replay configuration respects disabled, enabled and unmatched table policy");
      auto info = createInfo(chart, settings, configuration, bga);
      int acquiredMode = 0;
      info.skinServices.acquire = [&](int keyMode) {
        acquiredMode = keyMode;
        return skin::GameplaySkinAcquisition{
            .disposition = skin::GameplaySkinAcquisitionDisposition::BuiltIn};
      };
      const auto created = ReplayPlayfieldPresentation::create(std::move(info));
      expect(created.presentation && acquiredMode == expected &&
                 created.presentation->builtInRenderer().hidesScratchLane() == (expected < 0),
             "replay skins and built-in scratch lane use the same policy");
    }
    // The exporter supplies the resolved table match to both normal and course preflight.
    const auto matched = replay_video_export::replayGameplayPresentationConfig(
        settings, 9.5F, chart, false, false, {}, assist_options::kOff, nullptr, -mode);
    auto info = createInfo(chart, settings, matched, bga);
    int acquiredMode = 0;
    info.skinServices.acquire = [&](int keyMode) {
      acquiredMode = keyMode;
      return skin::GameplaySkinAcquisition{
          .disposition = skin::GameplaySkinAcquisitionDisposition::BuiltIn};
    };
    const auto created = ReplayPlayfieldPresentation::create(std::move(info));
    expect(created.presentation && acquiredMode == -mode &&
               created.presentation->builtInRenderer().hidesScratchLane(),
           "matching table selection reaches replay skin and hidden scratch lane");
  }
}

void testReplayExportConfigCarriesBpmGuide() {
  AppSettings settings;
  bms_parser::Chart chart;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 180.0;

  const auto configuration =
      replay_video_export::replayGameplayPresentationConfig(
          settings, 9.5F, chart, false, false, {},
          assist_options::kBpmGuide);
  expect(configuration.bpmGuideEnabled,
         "replay export carries the recorded BPM Guide setting into skin projection");
}

void testCourseNoSpeedReplayExportConfigOverridesProfileSettings() {
  AppSettings settings;
  settings.visibleTimeDurationMilliseconds = 1'001;
  settings.gameplayHispeed = 1.75F;
  settings.hispeedFixMode = AppSettings::HiSpeedFixMode::Main;
  settings.visibleTimeUseMilliseconds = true;
  settings.presentation().noteStartPositionPercent = 40;
  settings.presentation().laneCoverEnabled = true;
  settings.constantScroll = true;

  bms_parser::Chart chart;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 120.0;

  const CourseConstraintRules constraints =
      courseConstraintSettingsFromJson(R"(["NO_SPEED"])").rules;
  const auto configuration =
      replay_video_export::replayGameplayPresentationConfig(
          settings, 9.5F, chart, false, false, constraints);
  expect(configuration.visibleTimeDurationMilliseconds == 1'001 &&
             configuration.configuredHispeed &&
             *configuration.configuredHispeed == 1.0F &&
             !configuration.visibleTimeUseMilliseconds &&
             !configuration.constantScroll &&
             configuration.hispeedFixMode == AppSettings::HiSpeedFixMode::Main &&
             configuration.laneCoverEnabled &&
             configuration.noteStartPositionPercent ==
                 AppSettings::kDefaultNoteStartPositionPercent,
         "course NO SPEED export applies the upstream Hi-Speed and cover overrides");
}

void testReplayExportConfigUsesLaneRendererMainBpmTieRule() {
  AppSettings settings;
  settings.hispeedFixMode = AppSettings::HiSpeedFixMode::Main;
  settings.visibleTimeDurationMilliseconds = 500;
  settings.presentation().noteStartPositionPercent = 0;

  bms_parser::Chart chart;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 180.0;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *first = new bms_parser::TimeLine(8, false);
  first->Bpm = 120.0;
  first->SetNote(0, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(first);
  auto *second = new bms_parser::TimeLine(8, false);
  second->Bpm = 180.0;
  second->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(second);

  const auto configuration =
      replay_video_export::replayGameplayPresentationConfig(
          settings, 8.0F, chart, false, false);
  expect(configuration.configuredHispeed &&
             std::abs(*configuration.configuredHispeed - 2.6666667F) <
                 0.0001F,
         "fixed MAIN Hi-Speed uses LaneRenderer's HashMap tie winner");
}

void testReplayExportPersonalBestAuthorityUsesSavedBestReplay() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *firstTimeline = new bms_parser::TimeLine(8, false);
  firstTimeline->Timing = 1'000;
  auto *secondTimeline = new bms_parser::TimeLine(8, false);
  secondTimeline->Timing = 2'000;
  measure->TimeLines.push_back(firstTimeline);
  measure->TimeLines.push_back(secondTimeline);
  firstTimeline->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
  secondTimeline->SetNote(2, new bms_parser::Note(bms_parser::Parser::NoWav));

  const ResultPreviousBestData previousBest{
      .score = 4, .maxScore = 4, .maxCombo = 2, .comboBreak = 0};
  const ReplayData savedBestReplay{
      .finalScore = 4,
      .events = {{.action = ReplayEventAction::Press,
                  .lane = 1,
                  .noteTimeMicros = 1'000,
                  .judgeTimeMicros = 1'000,
                  .judgement = PGreat,
                  .score = 2},
                 {.action = ReplayEventAction::Press,
                  .lane = 2,
                  .noteTimeMicros = 2'000,
                  .judgeTimeMicros = 2'000,
                  .judgement = PGreat,
                  .score = 4}}};
  const ReplayData exportedReplay{};

  const auto target = result_presentation::bestScoreTargetForReplay(
      chart, exportedReplay, previousBest, &savedBestReplay);
  expect(target.enabled && target.finalScore == 4 &&
             target.usesReplayProgression &&
             pacemaker::targetScoreAtPlayedNotes(target, 1) == 2,
         "replay export restores the personal-best graph independently of the selected pacemaker");

  const auto authority = result_presentation::gameplayBestScoreAuthorityForReplay(
      chart, exportedReplay, previousBest, &savedBestReplay);
  expect(authority.bestScore == 4 && authority.bestScoreTarget.enabled &&
             authority.bestScoreTarget.finalScore == 4 &&
             authority.bestScoreTarget.usesReplayProgression &&
             pacemaker::targetScoreAtPlayedNotes(authority.bestScoreTarget, 1) ==
                 2,
         "course replay gameplay authority retains the saved best score and its BEST ghost progression");
}

void testCourseReplayPacemakerTracksAppliedStageJudgements() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  const ReplayData replay{};
  const auto target = result_presentation::pacemakerTargetForReplay(
      chart, replay, pacemaker::kTargetMax, std::nullopt, nullptr);
  RhythmState state(&chart, false);
  state.configureGauge(GaugeType::Normal, GaugeAutoShiftMode::None);

  pacemaker::applyReplayEventToState(
      state, {.action = ReplayEventAction::Press,
              .lane = 1,
              .judgement = PGreat,
              .diffMicros = -12,
              .gauge = 72.5F,
              .gaugeType = GaugeType::Normal,
              .combo = 1,
              .score = 2});
  const auto snapshot = pacemaker::snapshotForState(target, state);

  expect(target.enabled && snapshot.enabled && snapshot.playedNotes == 1 &&
             snapshot.currentScore == 2 && snapshot.targetScore == 2 &&
             snapshot.delta == 0,
         "course replay pacemaker advances from each applied stage judgement");
}

void testReplayPacemakerUsesConsumedPmsIdentities() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 9;
  chart.Meta.TotalNotes = 1;
  RhythmState state(&chart, false);
  const pacemaker::Target target{.enabled = true, .finalScore = 2,
                                 .maxScore = 2, .totalNotes = 1};
  pacemaker::applyReplayEventToState(state,
      {.action = ReplayEventAction::Press, .judgement = Bad});
  expect(pacemaker::snapshotForState(target, state).playedNotes == 0,
         "PMS nonvanishing BAD does not advance the replay pacemaker");
  pacemaker::applyReplayEventToState(state,
      {.action = ReplayEventAction::Miss, .judgement = None});
  expect(pacemaker::snapshotForState(target, state).playedNotes == 1 &&
             state.judgeCount[Poor] == 0,
         "suppressed PMS miss advances the replay pacemaker without POOR");
  ReplayData replay;
  replay.chartMeta = chart.Meta;
  replay.events = {{.action = ReplayEventAction::Press, .judgement = Bad},
                   {.action = ReplayEventAction::Press, .judgement = PGreat, .score = 2}};
  expect(pacemaker::buildReplayScoreProgression(replay, 1) == std::vector<int>({0, 2}),
         "PMS BEST ghost progression does not consume nonvanishing BAD");
}

void testReplayExportJudgementAuthorityRetainsFastSlowCounters() {
  replay_video_export::ReplayJudgementAuthorityPlayback authority;
  authority.recordApplied({.action = ReplayEventAction::Press,
                            .judgement = PGreat,
                            .diffMicros = -12});
  authority.recordApplied({.action = ReplayEventAction::Press,
                            .judgement = Great,
                            .diffMicros = 34});
  authority.recordApplied({.action = ReplayEventAction::Miss,
                            .judgement = Kpoor,
                            .diffMicros = -56});

  authority.recordApplied({.action = ReplayEventAction::Press,
                            .judgement = Good, .diffMicros = 0});

  const auto &counters = authority.judgementCounters();
  const auto &fastSlow = authority.judgementFastSlowCounters();
  expect(counters.at(PGreat) == 1 && counters.at(Great) == 1 &&
             counters.at(Kpoor) == 1 && fastSlow.at(PGreat).fast == 1 &&
             fastSlow.at(PGreat).slow == 0 && fastSlow.at(Great).fast == 0 &&
             fastSlow.at(Great).slow == 1 && fastSlow.at(Kpoor).fast == 1 &&
             fastSlow.at(Kpoor).slow == 0 && fastSlow.at(Good).fast == 1,
         "replay export retains per-judgement FAST/SLOW authority like replay watch");
}

void testFirstExportFrameRefreshesPreparedRendererGeometry() {
  configureTestGameplayCamera(1920, 1080);
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "export-geometry replay adapter is created");
    return;
  }
  const float primaryUpperBound =
      created.presentation->builtInRenderer().projectionTraversal().upperBound;
  const std::uint64_t primaryGeometryRevision =
      created.presentation->builtInRenderer().touchLayoutRevision();

  configureTestGameplayCamera(3840, 1600);
  RenderContext context;
  (void)created.presentation->renderFrame(context, {.serial = 1}, {});
  const float exportUpperBound =
      created.presentation->builtInRenderer().projectionTraversal().upperBound;
  const std::uint64_t exportGeometryRevision =
      created.presentation->builtInRenderer().touchLayoutRevision();
  expect(exportUpperBound != primaryUpperBound &&
             exportGeometryRevision != primaryGeometryRevision,
         std::string("first non-primary-aspect export frame refreshes prepared "
                     "BMSRenderer geometry (primary=") +
             std::to_string(primaryUpperBound) +
             ", export=" + std::to_string(exportUpperBound) + ")");

  configureTestGameplayCamera(1920, 1080);
}

void testReplayGameplayFrameStateMirrorsLiveTimerAndStartClocks() {
  bms_parser::Chart chart;
  chart.Meta.PlayLength = 120'000'000;
  chart.Meta.TotalLength = 130'000'000;
  ReplayData replay;
  AppSettings settings;
  settings.audioOffsetMs = 20;
  settings.visualOffsetMs = 10;
  settings.notesDisplayTimingMilliseconds = -37;
  preparation::Plan plan;
  plan.playback = {.percent = 100};
  plan.playbackStartTimeMicros = -2'000'000;
  plan.metronome.enabled = true;
  plan.metronome.startTimeMicros = -1'000'000;

  const auto initial = replay_video_export::replayGameplayFrameState(
      plan, chart, replay, settings, 1, 0);
  expect(initial.clock.serial == 1 &&
             initial.clock.visualTimeMicros == -1'990'000 &&
             initial.clock.gameplayTimeMicros == -1'980'000 &&
             !initial.clock.playTimer.active &&
             initial.clock.playTimer.startMicros == 0 &&
             initial.clock.playTimer.elapsedMillisExact &&
             initial.clock.playTimer.playtimeMillis == 125'000 &&
             initial.sceneStartMicros == -1'990'000 &&
             initial.playStartMicros == 0,
         "initial export frame mirrors live scene/play/timer authority");

  const auto gameplay = replay_video_export::replayGameplayFrameState(
      plan, chart, replay, settings, 2, 2'000'000);
  expect(gameplay.clock.serial == 2 &&
             gameplay.clock.visualTimeMicros == 10'000 &&
             gameplay.clock.gameplayTimeMicros == 20'000 &&
             gameplay.clock.replayTouchTimeMicros == 20'000 &&
             gameplay.clock.bgaTimeMicros == 20'000 &&
             gameplay.clock.playTimer.active &&
             gameplay.clock.playTimer.startMicros == 0 &&
             gameplay.clock.playTimer.elapsedMillisExact &&
             gameplay.clock.playTimer.playtimeMillis == 125'000,
         "gameplay export frame keeps Timer 41 and progress authority live");
  expect(replay_video_export::replayGameplayNoteDisplayTimeMicros(
             gameplay, settings) == -27'000,
         "replay projection derives note display time from the shared settings");
}

void testReplayGameplayGaugeAuthorityPreservesRecordedLowerBound() {
  ReplayData replay;
  replay.gaugeAutoShift = GaugeAutoShiftMode::BestClear;
  replay.gaugeAutoShiftLowerBound = GaugeType::Easy;
  PlayfieldAuthorityUpdate authority;

  replay_video_export::applyReplayGameplayGaugeAuthority(
      authority, replay, GaugeType::Hard, 37.5F);

  expect(authority.gaugeType == GaugeType::Hard &&
             authority.gaugeAutoShift == GaugeAutoShiftMode::BestClear &&
             authority.gaugeAutoShiftLowerBound == GaugeType::Easy &&
             authority.currentGauge == 37.5F,
         "replay export authority retains the recorded gauge auto-shift lower bound");
}

void testReplayPacemakerStopsAtDetectedGaugeFailure() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 100;
  const pacemaker::Target target{.enabled = true, .finalScore = 180,
                                 .maxScore = 200, .totalNotes = 100};
  for (const auto action : {ReplayEventAction::Miss, ReplayEventAction::Gauge,
                            ReplayEventAction::Mine}) {
    ReplayData replay;
    replay.initialGaugeType = GaugeType::Hard;
    replay.events = {{.action = action, .songTimeMicros = 1'000,
                      .judgement = action == ReplayEventAction::Mine ? None : Bad,
                      .gauge = 0, .gaugeType = GaugeType::Hard}};
    RhythmState state(&chart, false);
    state.configureGauge(GaugeType::Hard, GaugeAutoShiftMode::None);
    pacemaker::applyReplayEventToState(state, replay.events.front());
    for (const auto mode : {GaugeAutoShiftMode::None, GaugeAutoShiftMode::Continue}) {
      replay.gaugeAutoShift = mode;
      // The exporter supplies a terminal failure time; Continue supplies none.
      const auto failure = mode == GaugeAutoShiftMode::None
          ? std::optional<long long>{1'000} : std::nullopt;
      for (const long long time : {999, 1'000, 1'001}) {
        PlayfieldAuthorityUpdate authority{
            .pacemakerStatus = pacemaker::snapshotForState(target, state),
            .failureAnimationActive = replay_video_export::replayGameplayFailureAnimationActive(time, failure)};
        replay_video_export::applyReplayGameplayGaugeAuthority(authority, replay, GaugeType::Hard, 0);
        const auto &snapshot = authority.pacemakerStatus;
        const bool stopped = failure && time >= *failure;
        expect(snapshot.scoreStopped == stopped,
               "replay pacemaker stops future score at the detected failure timestamp");
        expect(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScoreMinus) ==
                   (stopped ? -180 : 2 * (100 - state.stagePassedNotes) - 180),
               "failed export Score minus converges to current score minus the target");
        expect(pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::ScorePlus) == -180 &&
                   pacemaker::displayDelta(snapshot, pacemaker::DisplayMode::Pace) == snapshot.delta,
               "failure propagation preserves Score plus and Pace");
      }
    }
  }
}

void testReplayGameplayRuntimeAuthorityCarriesApplicationClocks() {
  PlayfieldAuthorityUpdate authority;

  replay_video_export::applyReplayGameplayRuntimeAuthority(
      authority, 60, 3'661'999, 2'000'000);

  expect(authority.currentFramesPerSecond == 60 &&
             authority.applicationUptimeMillis == 3'663'999,
         "replay export authority advances runtime clocks from the encoded "
         "frame even when the application loop is blocked");
}

void testReplayGameplayTargetOptionAuthorityUsesSourceDefault() {
  PlayfieldAuthorityUpdate authority;

  replay_video_export::applyReplayGameplayTargetOptionAuthority(authority);

  expect(authority.targetPlayOption.has_value() &&
             *authority.targetPlayOption == 0,
         "replay export installs Beatoraja's default target score option");
}

void testReplayGameplaySpeedUsesNoteDisplayClock() {
  PlayfieldChartVisualModel model;
  model.initialBpm = 120.0;
  model.timelines = {
      {.id = 1,
       .timeMicros = 1'000'000,
       .bpm = 150.0,
       .scrollRate = 0.5,
       .speed = 0.5,
       .hasSpeedObject = true},
      {.id = 2,
       .timeMicros = 2'000'000,
       .bpm = 180.0,
       .scrollRate = 1.5,
       .speed = 1.5,
       .hasSpeedObject = true},
  };
  model.speedPoints = {
      {.timeMicros = 1'000'000, .speed = 0.5},
      {.timeMicros = 2'000'000, .speed = 1.5},
  };
  replay_video_export::ReplayGameplayFrameState frame;
  frame.clock.visualTimeMicros = 1'500'000;
  AppSettings settings;
  settings.notesDisplayTimingMilliseconds = 500;

  const auto authority =
      replay_video_export::replayGameplayTimelineAuthority(model, frame,
                                                            settings);
  expect(std::abs(authority.bpm - 180.0) < 0.000001 &&
             std::abs(authority.scrollRate - 1.5) < 0.000001 &&
             std::abs(authority.speedMultiplier - 1.5) < 0.000001,
         "replay export samples BPM, SCROLL, and SPEED on the same offset "
         "note display clock");

  settings.constantScroll = true;
  const auto constantAuthority =
      replay_video_export::replayGameplayTimelineAuthority(model, frame,
                                                            settings);
  const auto noSpeedAuthority =
      replay_video_export::replayGameplayTimelineAuthority(model, frame,
                                                            settings, true);
  expect(std::abs(constantAuthority.speedMultiplier - 1.0) < 0.000001 &&
             std::abs(noSpeedAuthority.speedMultiplier - 1.5) < 0.000001,
         "course NO SPEED disables Constant while preserving authored SPEED");
}

void testReplayGameplayFailureAnimationStartsAtFailureClock() {
  expect(!replay_video_export::replayGameplayFailureAnimationActive(
             999'999, 1'000'000) &&
             replay_video_export::replayGameplayFailureAnimationActive(
                 1'000'000, 1'000'000) &&
             !replay_video_export::replayGameplayFailureAnimationActive(
                 2'000'000, std::nullopt),
         "replay export starts the failed animation at the recorded failure clock");
}

void testReplayGameplayStatePlayDeadlineMatchesPinnedBmsPlayer() {
  bms_parser::Chart chart;
  chart.Meta.PlayLength = 10'000'000;
  chart.Meta.TotalLength = 25'000'000;
  ReplayData replay;

  expect(replay_video_export::replayGameplayStatePlayDeadlineMicros(
             chart, replay) == 15'000'000,
         "manual replay export retains BMSPlayer's final five-second state-play margin");
  // A recorded autoplay is still BMSPlayerMode.REPLAY. Only its separately
  // launched AUTOPLAY mode selects model.getLastTime().
  replay.autoPlay = true;
  expect(replay_video_export::replayGameplayStatePlayDeadlineMicros(
             chart, replay) == 15'000'000,
         "recorded autoplay replay retains BMSPlayer REPLAY mode's last-note deadline");
  AppSettings settings;
  preparation::Plan plan;
  const auto autoplayReplayFrame = replay_video_export::replayGameplayFrameState(
      plan, chart, replay, settings, 1, 0);
  expect(autoplayReplayFrame.clock.playTimer.playtimeMillis == 15'000,
         "recorded autoplay replay exposes the same last-note TIMER_PLAY deadline");
}

void testReplayGameplayTransitionIgnoresChartTailAfterLastLaneNote() {
  bms_parser::Chart chart;
  chart.Meta.PlayLength = 10'000'000;
  chart.Meta.TotalLength = 80'000'000;
  ReplayData replay;
  preparation::Plan plan;

  expect(replay_video_export::replayGameplayTransitionDurationMicros(
             chart, replay, plan, 0) == 16'000'000,
         "replay gameplay transition uses last-note state-play and transition "
         "windows rather than the chart tail");
}

void testReplayAudioTailDoesNotExtendGameplayFrames() {
  constexpr long long gameplayEndMicros = 17'000'000;
  constexpr long long trailingVisualEndMicros = 80'000'000;
  expect(replay_video_export::replayPostGameplayTailDurationMicros(
             gameplayEndMicros, gameplayEndMicros, true) == 10'000'000,
         "scheduled chart/BGA timelines after STATE_FINISHED do not extend "
         "the result screen");
  expect(replay_video_export::replayPostGameplayTailDurationMicros(
             gameplayEndMicros, gameplayEndMicros, false) == 0,
         "scheduled chart/BGA timelines do not add a no-result export tail");
  expect(replay_video_export::replayPostGameplayTailDurationMicros(
             gameplayEndMicros, trailingVisualEndMicros, true) == 63'000'000,
         "an already-rendered audio tail remains aligned with the result "
         "screen without extending gameplay frames");
}

void testReplayLaneCoverResetIsOneFramePulseForNormalAndCoursePlayback() {
  const std::vector<ReplayLaneCoverEvent> events = {
      {.songTimeMicros = 1'000,
       .noteStartPositionPercent = 35,
       .laneCoverEnabled = false,
       .resetVisibleTimeReference = true}};
  for (int path = 0; path < 2; ++path) {
    replay_video_export::ReplayLaneCoverPlayback playback(20, true);
    const auto before = playback.advance(events, 999);
    const auto eventFrame = playback.advance(events, 1'000);
    const auto nextFrame = playback.advance(events, 1'001);
    expect(before.percent == 20 && before.enabled &&
               !before.resetVisibleTimeReference && eventFrame.percent == 35 &&
               !eventFrame.enabled &&
               eventFrame.resetVisibleTimeReference && nextFrame.percent == 35 &&
               !nextFrame.enabled && !nextFrame.resetVisibleTimeReference,
           path == 0 ? "normal lane-cover reset is a one-frame pulse"
                     : "course lane-cover reset is a one-frame pulse");
  }
}

void testReplayLaneCoverInitialStateUsesReplaySetup() {
  ReplayData replay;
  replay.initialLaneCoverPercent = 37;
  replay.initialLaneCoverEnabled = true;
  replay.hasInitialLaneCoverState = true;
  AppSettings settings;
  settings.presentation().noteStartPositionPercent = 12;
  settings.presentation().laneCoverEnabled = false;

  const auto replayInitial = replay_video_export::replayLaneCoverInitialState(
      replay, settings, false);
  replay.initialCoverState = {.laneCoverPercent = 37.4F, .laneCoverEnabled = true,
                              .liftEnabled = true, .liftRatio = 0.25F,
                              .hiddenEnabled = true, .hiddenRatio = 0.15F};
  const auto fineInitial = replay_video_export::replayLaneCoverInitialState(
      replay, settings, false);
  replay_video_export::ReplayLaneCoverPlayback playback(
      fineInitial.percent, fineInitial.enabled, fineInitial.coverState);
  auto adjusted = *replay.initialCoverState;
  adjusted.hiddenRatio = 0.2F;
  const std::vector<ReplayLaneCoverEvent> events{{
      .songTimeMicros = 0, .noteStartPositionPercent = 37, .laneCoverEnabled = true,
      .changeKind = ReplayLaneCoverChangeKind::Hidden, .coverState = adjusted}};
  const auto frame = playback.advance(events, 0);
  expect(fineInitial.coverState == *replay.initialCoverState &&
             frame.percent == 37.4F && frame.coverState == adjusted &&
             frame.transitions.size() == 1 && frame.transitions[0].coverState == adjusted,
         "export retains fine initial covers and lower-cover transitions");
  const auto noSpeedInitial = replay_video_export::replayLaneCoverInitialState(
      replay, settings, true);
  expect(replayInitial.percent == 37 && replayInitial.enabled &&
             noSpeedInitial.percent ==
                 AppSettings::kDefaultNoteStartPositionPercent &&
             !noSpeedInitial.enabled,
         "replay exports start lane-cover playback from recorded setup while "
         "no-speed courses retain their enforced default");
}

void testReplayLaneCoverPlaybackRetainsEveryCoalescedTransition() {
  const std::vector<ReplayLaneCoverEvent> events = {
      {.songTimeMicros = 1'000,
       .noteStartPositionPercent = 35,
       .laneCoverEnabled = true,
       .changeKind = ReplayLaneCoverChangeKind::Value,
       .resetVisibleTimeReference = true},
      {.songTimeMicros = 1'000,
       .noteStartPositionPercent = 35,
       .laneCoverEnabled = false,
       .changeKind = ReplayLaneCoverChangeKind::Enabled},
  };
  replay_video_export::ReplayLaneCoverPlayback playback(20, true);
  const auto frame = playback.advance(events, 1'000);
  expect(frame.transitions.size() == 2 &&
             frame.transitions[0].changeKind ==
                 ReplayLaneCoverChangeKind::Value &&
             frame.transitions[0].percent == 35 &&
             frame.transitions[0].enabled &&
             frame.transitions[0].resetVisibleTimeReference &&
             frame.transitions[1].changeKind ==
                 ReplayLaneCoverChangeKind::Enabled &&
             frame.transitions[1].percent == 35 &&
             !frame.transitions[1].enabled,
         "coalesced replay lane-cover changes retain their recorded order");
}

void testReplayLaneCoverChangesUseBeatorajaHiSpeedTransitions() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.Bpm = 120.0;
  chart.Meta.MinBpm = 120.0;
  chart.Meta.MaxBpm = 120.0;
  AppSettings settings;
  settings.hispeedFixMode = AppSettings::HiSpeedFixMode::Start;
  settings.visibleTimeDurationMilliseconds = 500;
  settings.presentation().noteStartPositionPercent = 0;
  settings.presentation().laneCoverEnabled = true;
  PlayfieldPresentationConfig configuration =
      replay_video_export::replayGameplayPresentationConfig(
          settings, 8.0F, chart, false, false);
  // The recorded configuration must win over the viewer's current covers.
  settings.presentation().laneCoverEnabled = false;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "replay Hi-Speed transition adapter is created");
    return;
  }

  created.presentation->applyAuthorityUpdate(
      {.currentBpm = 240.0,
       .laneCoverPercent = 50,
       .laneCoverEnabled = true,
       .laneCoverChanged = true,
       .laneCoverChangeKind = ReplayLaneCoverChangeKind::Value,
       .resetLaneCoverVisibleTimeReference = true});
  const auto afterCover =
      created.presentation->captureVisualStateForTesting({});
  expect(afterCover.configuration.configuredHispeed &&
             std::abs(*afterCover.configuration.configuredHispeed - 1.0F) <
             0.0001F,
         "replay cover auto-adjust resets fixed Hi-Speed against current BPM");

  created.presentation->applyAuthorityUpdate(
      {.currentBpm = 240.0,
       .laneCoverPercent = 50,
       .laneCoverEnabled = false,
       .laneCoverChanged = true,
       .laneCoverChangeKind = ReplayLaneCoverChangeKind::Enabled});
  const auto afterToggle =
      created.presentation->captureVisualStateForTesting({});
  expect(afterToggle.configuration.configuredHispeed &&
             std::abs(*afterToggle.configuration.configuredHispeed - 1.0F) <
             0.0001F && !afterToggle.configuration.laneCoverEnabled,
         "replay cover toggle changes no fixed Hi-Speed state");
}

void testUnsubmittedReplayFrameReleasesItsPreparedBga() {
  TestBga bga;
  PresentationFrameResult frame{
      .frameSerial = 17,
      .outcome = PresentationFrameOutcome::CriticalFailure,
      .submittedMode = PresentationMode::Skin,
      .bgaCompositeMode = GameplayBgaCompositeMode::EmbeddedSkin,
      .preparedBga = PreparedGameplayBgaFrame{.sequence = 71},
  };

  replay_video_export::releaseUnsubmittedReplayGameplayBga(bga, frame);
  expect(bga.finalizeCalls == 1,
         "an export-aborted presentation frame releases its BGA lease");
}

void testSelectedNormalPreflightAndDestructionUseRendererOwnership() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.PlayLength = 120'000'000;
  ReplayData replay;
  AppSettings settings;
  preparation::Plan plan;
  plan.playbackStartTimeMicros = -2'000'000;
  plan.metronome.enabled = true;
  plan.metronome.startTimeMicros = -1'000'000;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  SelectedSkinFixture fixture;
  std::mutex rendererMutex;
  std::atomic<bool> exportActive{false};
  display::RendererAccessCoordinator rendererAccess(rendererMutex,
                                                    exportActive);
  bool creationBlockedDisplay = false;
  *fixture.createObserver = [&]() {
    std::string error;
    creationBlockedDisplay =
        !rendererAccess.tryAcquireDisplay(error).has_value();
  };

  std::unique_ptr<ReplayPlayfieldPresentation> presentation;
  const auto failure = replay_video_export::preflightReplayGameplayPresentation(
      chart, replay, settings, plan, configuration, 3840, 2160,
      {.playerName = "preflight-player"}, bga,
      fixture.services(), rendererAccess, presentation);
  expect(!failure && presentation != nullptr && creationBlockedDisplay &&
             fixture.receivedInitialState->has_value() &&
             (*fixture.receivedInitialState)->clock.serial == 1 &&
             (*fixture.receivedInitialState)->sceneStartMicros == -2'000'000 &&
             (*fixture.receivedInitialState)->playStartMicros == 0 &&
             (*fixture.receivedInitialState)->authority.playerName ==
                 "preflight-player" &&
             fixture.receivedInitialProjection->has_value() &&
             (*fixture.receivedInitialProjection)->frameSerial == 1 &&
             fixture.receivedSafeUiBounds->has_value() &&
             (*fixture.receivedSafeUiBounds)->width == 1920.0 &&
             (*fixture.receivedSafeUiBounds)->height == 1080.0,
         "selected production preflight has valid state/projection/logical bounds under renderer ownership");
  const auto timing = presentation == nullptr
                          ? std::optional<skin::SkinGameplayTiming>{}
                          : presentation->selectedSkinGameplayTiming();
  expect(timing.has_value() && timing->finishMarginMillis == 701 &&
             timing->fadeoutMillis == 702,
         "selected replay presentation retains its authored end-animation timing");
  constexpr int exportFps = 60;
  const long long selectedGameplayDuration =
      replay_video_export::replayGameplayDurationWithSelectedSkinAnimation(
          chart, replay, plan, 0, exportFps, chart.Meta.PlayLength, false,
          presentation.get());
  const long long expectedSkinDeadlineMicros =
      chart.Meta.PlayLength + 5'000'000 + 701'000 + 702'000;
  const long long exportFrameMicros =
      (1'000'000LL + exportFps - 1) / exportFps;
  expect(selectedGameplayDuration ==
             plan.realTimeAtGameplayTime(expectedSkinDeadlineMicros, 0) +
                 3 * exportFrameMicros,
         "selected replay export retains the end-of-notes, finish-margin, and fadeout frames");
  if (!presentation) {
    return;
  }

  bool destructionBlockedDisplay = false;
  presentation->setDestructionObserverForTesting([&]() {
    std::string error;
    destructionBlockedDisplay =
        !rendererAccess.tryAcquireDisplay(error).has_value();
  });
  replay_video_export::destroyReplayGameplayPresentation(rendererAccess,
                                                         presentation);
  std::string error;
  expect(destructionBlockedDisplay && presentation == nullptr &&
             rendererAccess.tryAcquireDisplay(error).has_value(),
         "presentation destruction stays inside renderer ownership and releases it afterward");
}

void testSelectedCourseStageCreationUsesExistingExportReservation() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.PlayLength = 120'000'000;
  ReplayData replay;
  AppSettings settings;
  preparation::Plan plan;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  SelectedSkinFixture fixture;
  std::mutex rendererMutex;
  std::atomic<bool> exportActive{false};
  display::RendererAccessCoordinator rendererAccess(rendererMutex,
                                                    exportActive);
  bool creationBlockedDisplay = false;
  *fixture.createObserver = [&]() {
    std::string error;
    creationBlockedDisplay =
        !rendererAccess.tryAcquireDisplay(error).has_value();
  };

  auto exportReservation = rendererAccess.acquireExport();
  std::unique_ptr<ReplayPlayfieldPresentation> presentation;
  const auto failure =
      replay_video_export::preflightReplayGameplayPresentationWithReservedRenderer(
          chart, replay, settings, plan, configuration, 1568, 1080,
          {.playerName = "course-export-player", .courseMode = true,
           .courseStageIndex = 0, .courseStageCount = 4},
          bga, fixture.services(), presentation);
  expect(!failure && presentation != nullptr && creationBlockedDisplay,
         "course rendering creates a selected skin under its existing export reservation");
  bool destructionBlockedDisplay = false;
  presentation->setDestructionObserverForTesting([&]() {
    std::string error;
    destructionBlockedDisplay =
        !rendererAccess.tryAcquireDisplay(error).has_value();
  });
  replay_video_export::destroyReplayGameplayPresentationWithReservedRenderer(
      presentation);
  expect(destructionBlockedDisplay && presentation == nullptr,
         "course rendering destroys a selected skin under its existing export reservation");
}

void testNoSelectionKeepsOneAdapter() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  auto info = createInfo(chart, settings, configuration, bga);
  info.replayTouchSamples = {{.action = ReplayTouchAction::Down,
                              .fingerId = 9,
                              .songTimeMicros = 120,
                              .x = 0.25F,
                              .y = 0.75F}};
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation != nullptr && !created.failure,
         "no selected skin creates one coordinator-backed replay adapter");
}

void testSelectedFailureRetainsFactoryDiagnostic() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  auto info = createInfo(chart, settings, configuration, bga);
  info.skinServices.acquire = [](int) {
    return skin::GameplaySkinAcquisition{
        .disposition = skin::GameplaySkinAcquisitionDisposition::Failed,
        .failure = skin::GameplaySkinAcquisitionFailure{
            .diagnostic = {.code = "skin.test.selected_failure",
                           .message = "selected skin failed",
                           .severity = skin::DiagnosticSeverity::Error}}};
  };
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation == nullptr && created.failure &&
             created.failure->diagnostic.code == "skin.test.selected_failure",
         "selected-skin factory failure has no replay adapter and retains its diagnostic");
}

void testUnavailableSelectedSkinStopsBeforeAnyFrameWork() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  auto info = createInfo(chart, settings, configuration, bga);
  info.skinServices.acquire = [](int) {
    return skin::GameplaySkinAcquisition{
        .disposition = skin::GameplaySkinAcquisitionDisposition::Failed,
        .failure = skin::GameplaySkinAcquisitionFailure{
            .diagnostic = {.code = "skin.lifecycle.activation_unavailable",
                           .message = "The selected gameplay skin is unavailable.",
                           .severity = skin::DiagnosticSeverity::Error}}};
  };
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation == nullptr && created.failure &&
             created.failure->diagnostic.code ==
                 "skin.lifecycle.activation_unavailable" &&
             bga.prepareCalls == 0 && bga.submitCalls == 0 &&
             bga.fullscreenCalls == 0,
         "unavailable selected skin retains its diagnostic before any BGA frame work");
}

void testRealNormalExportPreflightStopsAudioAndMp4Work() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  ReplayData replay;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  GameplaySkinSessionServices skinServices{
      .acquire = [](int) {
        return skin::GameplaySkinAcquisition{
            .disposition = skin::GameplaySkinAcquisitionDisposition::Failed,
            .failure = skin::GameplaySkinAcquisitionFailure{
                .diagnostic = {
                    .code = "skin.lifecycle.activation_unavailable",
                    .message = "The selected gameplay skin is unavailable.",
                    .severity = skin::DiagnosticSeverity::Error}}};
      }};
  preparation::Plan plan;
  std::mutex rendererMutex;
  std::atomic<bool> exportActive{false};
  display::RendererAccessCoordinator rendererAccess(rendererMutex,
                                                    exportActive);
  std::unique_ptr<ReplayPlayfieldPresentation> presentation;
  const auto preflight = replay_video_export::preflightReplayGameplayPresentation(
      chart, replay, settings, plan, configuration, 1280, 720, {}, bga,
      std::move(skinServices), rendererAccess, presentation);
  int fakeAudioWork = 0;
  int fakeMp4Work = 0;
  const auto result = replay_video_export::runPreflightGatedNormalExport(
      [&]() { return preflight; }, [&]() -> ReplayVideoExportResult {
        ++fakeAudioWork;
        ++fakeMp4Work;
        return {.success = true};
      });
  expect(!result.success &&
             result.message.contains("skin.lifecycle.activation_unavailable") &&
             presentation == nullptr && fakeAudioWork == 0 &&
             fakeMp4Work == 0,
         "real selected-skin preflight stops normal audio and MP4 work");
}

struct CoursePreflightStage {
  bms_parser::Chart chart;
  ReplayData replay;
  GameplaySkinSessionServices skinServices;
  std::unique_ptr<ReplayPlayfieldPresentation> presentation;
};

struct FakeMediaWork {
  int calls = 0;
};

CoursePreflightStage readyStage(int keyMode) {
  CoursePreflightStage stage{
          .skinServices = {.acquire = [](int) {
            return skin::GameplaySkinAcquisition{
                .disposition = skin::GameplaySkinAcquisitionDisposition::BuiltIn};
          }}};
  stage.chart.Meta.KeyMode = keyMode;
  return stage;
}

CoursePreflightStage unavailableStage(int keyMode) {
  CoursePreflightStage stage{
          .skinServices = {.acquire = [](int) {
            return skin::GameplaySkinAcquisition{
                .disposition = skin::GameplaySkinAcquisitionDisposition::Failed,
                .failure = skin::GameplaySkinAcquisitionFailure{
                    .diagnostic = {
                        .code = "skin.lifecycle.activation_unavailable",
                        .message = "The selected gameplay skin is unavailable.",
                        .severity = skin::DiagnosticSeverity::Error}}};
          }}};
  stage.chart.Meta.KeyMode = keyMode;
  return stage;
}

std::optional<ReplayVideoExportResult>
preflightCourseFor(CoursePreflightStage ready, CoursePreflightStage unavailable) {
  AppSettings settings;
  TestBga bga;
  preparation::Plan plan;
  std::mutex rendererMutex;
  std::atomic<bool> exportActive{false};
  display::RendererAccessCoordinator rendererAccess(rendererMutex,
                                                    exportActive);
  std::optional<skin::SkinGameplayTiming> readyTiming;
  std::optional<skin::SkinGameplayTiming> unavailableTiming;
  std::optional<skin::RuntimeSkinConfigurationSelection> readyRuntimeSelection;
  std::optional<skin::RuntimeSkinConfigurationSelection>
      unavailableRuntimeSelection;
  std::vector<replay_video_export::CourseReplayGameplayPreflightStage> stages;
  stages.reserve(2);
  stages.push_back({.chart = ready.chart,
                    .replay = ready.replay,
                    .preparationPlan = plan,
                    .configuration = {},
                    .exportWidth = 1280,
                    .exportHeight = 720,
                    .skinServices = std::move(ready.skinServices),
                    .presentation = ready.presentation,
                    .selectedSkinTiming = readyTiming,
                    .runtimeSelection = readyRuntimeSelection});
  stages.push_back({.chart = unavailable.chart,
                    .replay = unavailable.replay,
                    .preparationPlan = plan,
                    .configuration = {},
                    .exportWidth = 1280,
                    .exportHeight = 720,
                    .skinServices = std::move(unavailable.skinServices),
                    .presentation = unavailable.presentation,
                    .selectedSkinTiming = unavailableTiming,
                    .runtimeSelection = unavailableRuntimeSelection});
  return replay_video_export::preflightCourseReplayGameplayPresentations(
      stages, bga, settings, rendererAccess);
}

void testRealCoursePreflightStopsAllMediaWorkForLaterSkinFailure() {
  FakeMediaWork fakeAudioWork;
  FakeMediaWork fakeEncoderWork;
  const auto result = replay_video_export::runPreflightGatedNormalExport(
      [&]() { return preflightCourseFor(readyStage(7), unavailableStage(14)); },
      [&]() -> ReplayVideoExportResult {
        ++fakeAudioWork.calls;
        ++fakeEncoderWork.calls;
        return {.success = true};
      });
  expect(!result.success &&
             result.message ==
                 "The selected gameplay skin is unavailable.\n\n"
                 "[skin.lifecycle.activation_unavailable]",
         "a later course stage preserves the complete selected-skin diagnostic");
  expect(fakeAudioWork.calls == 0 && fakeEncoderWork.calls == 0,
         "course failure has no partial media output");
}

void testSelectedCoursePreflightUsesNonWidescreenLogicalBounds() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.PlayLength = 90'000'000;
  ReplayData replay;
  AppSettings settings;
  preparation::Plan plan;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  SelectedSkinFixture fixture;
  std::mutex rendererMutex;
  std::atomic<bool> exportActive{false};
  display::RendererAccessCoordinator rendererAccess(rendererMutex,
                                                    exportActive);
  std::unique_ptr<ReplayPlayfieldPresentation> presentation;
  std::optional<skin::SkinGameplayTiming> selectedSkinTiming;
  std::optional<skin::RuntimeSkinConfigurationSelection> runtimeSelection;
  std::vector<replay_video_export::CourseReplayGameplayPreflightStage> stages;
  stages.push_back({.chart = chart,
                    .replay = replay,
                    .preparationPlan = plan,
                    .configuration = configuration,
                    .exportWidth = 3840,
                    .exportHeight = 1600,
                    .initialAuthority = {.playerName = "course-player",
                                         .courseMode = true,
                                         .courseStageIndex = 0,
                                         .courseStageCount = 1,
                                         .courseStageTitles = {"course-stage"}},
                    .skinServices = fixture.services(),
                    .presentation = presentation,
                    .selectedSkinTiming = selectedSkinTiming,
                    .runtimeSelection = runtimeSelection});
  const auto failure =
      replay_video_export::preflightCourseReplayGameplayPresentations(
          stages, bga, settings, rendererAccess);
  expect(!failure && presentation == nullptr &&
             selectedSkinTiming.has_value() &&
             runtimeSelection.has_value() &&
             fixture.receivedSafeUiBounds->has_value() &&
             (*fixture.receivedSafeUiBounds)->width == 1920.0 &&
             (*fixture.receivedSafeUiBounds)->height == 800.0 &&
             fixture.receivedInitialState->has_value() &&
             (*fixture.receivedInitialState)->clock.serial == 1,
         "course selected-skin preflight validates logical bounds without retaining a session");
  expect((*fixture.receivedInitialState)->authority.playerName ==
                 "course-player" &&
             (*fixture.receivedInitialState)->authority.courseMode &&
             (*fixture.receivedInitialState)->authority.courseStageIndex == 0 &&
             (*fixture.receivedInitialState)->authority.courseStageCount == 1 &&
             (*fixture.receivedInitialState)->authority.courseStageTitles ==
                 std::vector<std::string>{"course-stage"},
         "course selected-skin preflight receives the same authoritative state as rendering");
  replay_video_export::destroyReplayGameplayPresentation(rendererAccess,
                                                         presentation);
}

void testSelectedReadySkinReceivesOneInitialSnapshotAndSubmitsSkinFrame() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  SelectedSkinFixture fixture;
  PlayfieldVisualState requestedInitial;
  requestedInitial.clock = {
      .serial = 7,
      .visualTimeMicros = 55'000,
      .gameplayTimeMicros = 44'000,
      .replayTouchTimeMicros = 120,
      .bgaTimeMicros = 33'000,
      .playTimer = {.active = true,
                    .startMicros = 0,
                    .elapsedMillisExact = true,
                    .playtimeMillis = 125'000}};
  requestedInitial.sceneStartMicros = -500'000;
  requestedInitial.playStartMicros = 0;
  auto info = createInfo(chart, settings, configuration, bga);
  info.skinServices = fixture.services();
  info.skinInput.initialState = &requestedInitial;
  info.skinInput.safeUiBounds =
      {.x = 0.0, .y = 0.0, .width = 1280.0, .height = 720.0};
  info.replayTouchSamples = {{.action = ReplayTouchAction::Down,
                              .fingerId = 4,
                              .songTimeMicros = 120,
                              .x = 0.2F,
                              .y = 0.8F}};
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation != nullptr && !created.failure &&
             *fixture.receivedInitialStateCount == 1 &&
             *fixture.receivedInitialProjectionCount == 1 &&
             *fixture.receivedTouchCount == 1 &&
             fixture.receivedInitialState->has_value() &&
             (*fixture.receivedInitialState)->clock == requestedInitial.clock &&
             (*fixture.receivedInitialState)->sceneStartMicros == -500'000 &&
             (*fixture.receivedInitialState)->playStartMicros == 0 &&
             fixture.receivedInitialProjection->has_value() &&
             (*fixture.receivedInitialProjection)->frameSerial == 7,
         "selected ready skin receives one complete initial state/projection with replay touches");
  if (!created.presentation) {
    return;
  }

  RenderContext context;
  const auto frame = created.presentation->renderFrame(
      context, {.serial = 8, .replayTouchTimeMicros = 120}, {});
  expect(frame.frameSerial == 8 &&
             frame.outcome == PresentationFrameOutcome::Ready &&
             frame.submittedMode == PresentationMode::Skin &&
             !created.presentation->lastFrameBuiltBuiltInPlanForTesting() &&
             bga.prepareCalls == 1 && bga.fullscreenCalls == 0,
         "selected ready skin renders one bounded skin frame without built-in submission");
}

void testSelectedSkinRuntimeFailureDoesNotSubmitBuiltIn() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  SelectedSkinFixture fixture;
  auto info = createInfo(chart, settings, configuration, bga);
  PlayfieldVisualState requestedInitial;
  requestedInitial.clock.serial = 1;
  info.skinServices = fixture.services();
  info.skinInput.initialState = &requestedInitial;
  info.skinInput.safeUiBounds =
      {.x = 0.0, .y = 0.0, .width = 1280.0, .height = 720.0};
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation != nullptr && !created.failure,
         "selected skin is ready before its frame-time failure");
  if (!created.presentation) {
    return;
  }

  bga.throwOnPrepare = true;
  RenderContext context;
  const auto frame = created.presentation->renderFrame(context, {.serial = 1}, {});
  expect(frame.outcome == PresentationFrameOutcome::CriticalFailure &&
             frame.failure &&
             frame.failure->diagnostic.code ==
                 "skin.presentation.bga_prepare_failed" &&
             bga.prepareCalls == 1 && bga.fullscreenCalls == 0,
         "selected runtime failure returns its diagnostic without built-in submission");
}

void testClassicLongHeadSuppressesJudgeHudAndBgaMissClock() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *headTimeline = new bms_parser::TimeLine(8, false);
  headTimeline->Timing = 1'000;
  auto *tailTimeline = new bms_parser::TimeLine(8, false);
  tailTimeline->Timing = 2'000;
  measure->TimeLines.push_back(headTimeline);
  measure->TimeLines.push_back(tailTimeline);
  auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav,
                                         bms_parser::LongNoteType::LongNote);
  auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav,
                                         bms_parser::LongNoteType::LongNote);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(1, head);
  tailTimeline->SetNote(1, tail);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  configuration.pacemakerDisplayMode = pacemaker::DisplayMode::ScoreMinus;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  expect(created.presentation != nullptr, "classic long-note adapter is created");
  if (!created.presentation) {
    return;
  }
  created.presentation->applyAuthorityUpdate({.completionCelebrationEligible = true});
  const ReplayEvent event{.action = ReplayEventAction::Press,
                          .lane = 1,
                          .noteTimeMicros = 1'000,
                          .judgeTimeMicros = 1'010,
                          .judgement = Great,
                          .diffMicros = 10,
                          .gauge = 0.73F};
  const PlayfieldJudgeEventClock clock{.songTimeMicros = 1'100,
                                       .visualTimeMicros = 1'050,
                                       .bgaTimeMicros = 1'025};
  expect(!created.presentation->applyReplayEvent(event, clock, true),
         "classic long-note head returns the exporter-equivalent suppressed HUD result");
  expect(created.presentation->scoreProjection().pendingClassicJudgements[Great] == 1,
         "Score minus retains accepted classic head score loss before tail judgement");
  created.presentation->releaseDueClassicLongNoteTails(1'999);
  const auto beforeTail =
      created.presentation->captureVisualStateForTesting({});
  expect(beforeTail.notes.size() == 2 && beforeTail.notes[0].longActive &&
             beforeTail.notes[1].longActive && !beforeTail.notes[1].judged,
         "classic long-note tail stays held before its authored release time");
  expect(beforeTail.completionCelebration.achievement == completion_celebration::Achievement::None,
         "classic LN head does not fire the native completion effect");
  expect(beforeTail.judgementIndicatorSampleCount == 1 &&
             beforeTail.judgementIndicatorSamples[0].judge.Diff == 10 &&
             beforeTail.judgementIndicatorSamples[0].visualTimeMicros == 1'050 &&
             beforeTail.lastJudge.judgement == None && beforeTail.score == 0 &&
             beforeTail.combo == 0,
         "classic LN head contributes immediate timing without a score HUD judgement");
  created.presentation->releaseDueClassicLongNoteTails(2'000);
  const auto afterTail = created.presentation->captureVisualStateForTesting({});
  expect(afterTail.notes.size() == 2 && !afterTail.notes[0].longActive &&
             !afterTail.notes[1].longActive && afterTail.notes[1].judged &&
             afterTail.notes[1].playedTimeMicros == 2'000,
         "adapter releases a due classic long-note tail at its authored time");
  ReplayEvent release = event;
  release.action = ReplayEventAction::Release;
  release.noteTimeMicros = 2'000;
  release.judgeTimeMicros = 2'000;
  release.combo = 1;
  release.score = 1;
  release.audioLanePressed = true;
  expect(created.presentation->applyReplayEvent(release, clock, true),
         "classic LN completion still updates its score HUD");
  expect(created.presentation->scoreProjection().pendingClassicJudgements[Great] == 0,
         "Score minus removes deferred loss once the tail is scored");
  const auto completed = created.presentation->captureVisualStateForTesting({});
  const auto laneOrder = chart.Meta.GetTotalLaneIndices();
  const auto laneIndex = std::ranges::find(laneOrder, event.lane) - laneOrder.begin();
  expect(completed.lanes.at(laneIndex).pressed,
         "a completed hold keeps the lane pressed until the physical lift");
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Release, .lane = 1},
      {.songTimeMicros = 2'100, .visualTimeMicros = 2'100}, false);
  expect(!created.presentation->captureVisualStateForTesting({}).lanes.at(laneIndex).pressed,
         "a legacy release without physical evidence still lifts the lane");
  expect(completed.judgementIndicatorSampleCount == 1 && completed.combo == 1 &&
             completed.score == 1,
         "classic LN completion does not duplicate its head timing sample");
  expect(completed.completionCelebration.achievement == completion_celebration::Achievement::Perfect &&
             completed.completionCelebration.startMicros == clock.visualTimeMicros,
         "classic LN final judgement fires Perfect in the replay visual clock domain");
  RenderContext context;
  const auto frame = created.presentation->renderFrame(
      context, {.serial = 1, .visualTimeMicros = 1'050}, {});
  expect(frame.outcome == PresentationFrameOutcome::Ready &&
             frame.submittedMode == PresentationMode::BuiltIn &&
             !bga.lastMissState.active,
         "classic long-note head remains lane-only and does not fan out a BGA miss");
}

void testChargeTimingSamplesAndMissFiltering() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  addLongNotePair(chart, bms_parser::LongNoteType::ChargeNote, 1, 1'000, 2'000);
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  expect(created.presentation != nullptr, "charge timing adapter is created");
  if (!created.presentation) return;
  const auto apply = [&](ReplayEventAction action, long long noteTime,
                         Judgement judgement, long long diff, bool sample = true) {
    (void)created.presentation->applyReplayEvent(
        {.action = action, .lane = 1, .noteTimeMicros = noteTime,
         .judgeTimeMicros = noteTime + diff, .judgement = judgement,
         .diffMicros = diff},
        {.visualTimeMicros = noteTime + diff}, sample);
    return created.presentation->captureVisualStateForTesting({});
  };
  expect(apply(ReplayEventAction::Press, 1'000, PGreat, -10)
                 .judgementIndicatorSampleCount == 1,
         "charge head timing is recorded once");
  const auto released = apply(ReplayEventAction::Release, 2'000, Great, 30);
  expect(released.judgementIndicatorSampleCount == 2 &&
             released.judgementIndicatorSamples[1].judge.Diff == 30,
         "charge release keeps its independent measured timing sample");
  const auto missed = apply(ReplayEventAction::Miss, 2'000, Poor, 200'000);
  expect(missed.judgementIndicatorSampleCount == 2 &&
             missed.lastJudge.judgement == Poor,
         "automatic misses change the HUD without adding timing samples");
  expect(apply(ReplayEventAction::Press, 1'000, Great, 15, false)
                 .judgementIndicatorSampleCount == 2,
         "replay timing sampling can be disabled without suppressing its HUD");
}

void testAutoplayReplayDoesNotSampleTiming() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  addLongNotePair(chart, bms_parser::LongNoteType::LongNote, 1, 1'000, 2'000);
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  ReplayData replay;
  replay.autoPlay = true;
  auto info = createInfo(chart, settings, configuration, bga);
  info.replayData = &replay;
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation != nullptr, "autoplay timing adapter is created");
  if (!created.presentation) return;
  for (const int lane : {1, 2}) {
    (void)created.presentation->applyReplayEvent(
        {.action = ReplayEventAction::Press, .lane = lane,
         .noteTimeMicros = 1'000, .judgement = PGreat, .combo = 1, .score = 2},
        {.visualTimeMicros = 1'000}, true);
  }
  const auto state = created.presentation->captureVisualStateForTesting({});
  expect(state.judgementIndicatorSampleCount == 0 &&
             state.lastJudge.judgement == PGreat && state.score == 2,
         "autoplay replay keeps its HUD without synthetic normal or classic LN timing");
}

void testReplayGraphAuthorityMatchesTheGameplayProducer() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = 1'000'000;
  timeline->Bpm = 120.0;
  timeline->Scroll = 1.0;
  timeline->SetNote(1, new bms_parser::Note(1));
  measure->TimeLines.push_back(timeline);

  const auto definition = gameplay::buildGameplayDefinition(chart, 0);
  gameplay::GameplaySimulation simulation(
      definition,
      {.judge = gameplay::CompiledGameplayJudge::from(Judge(3)),
       .attempt = {.gaugeAutoShift = GaugeAutoShiftMode::BestClear}});
  const GaugeStateSnapshot initialGaugeState =
      simulation.scoreState().gaugeSnapshot();
  (void)simulation.advanceTo(1'200'000, 1'200'000);
  const auto judged = simulation.pressLane(
      1, {.songTimeMicros = 1'200'000,
          .laneBeamTimeMicros = 1'200'000});
  expect(judged.hasJudge && judged.hasReplayEvent,
         "replay graph fixture produces one authoritative replay event");
  if (!judged.hasReplayEvent) {
    return;
  }

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  PlayfieldAuthorityUpdate authority;
  authority.gaugeRules = simulation.scoreState().gaugeRules();
  authority.gaugeType = initialGaugeState.gaugeType;
  authority.gaugeAutoShift = initialGaugeState.gaugeAutoShift;
  authority.gaugeAutoShiftLowerBound =
      initialGaugeState.gaugeAutoShiftLowerBound;
  authority.currentGauge = initialGaugeState.currentGauge;
  authority.graphGaugeState = initialGaugeState;
  PlayfieldVisualState initialVisualState;
  initialVisualState.authority = authority;
  auto info = createInfo(chart, settings, configuration, bga);
  info.timingWindows = Judge(3).timingWindows;
  info.skinInput.initialState = &initialVisualState;
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation != nullptr,
         "replay graph presentation is created");
  if (!created.presentation) {
    return;
  }
  const ReplayEvent replay{
      .action = ReplayEventAction::Press,
      .lane = judged.replayEvent.lane,
      .noteTimeMicros = judged.replayEvent.noteTimeMicros,
      .songTimeMicros = judged.replayEvent.songTimeMicros,
      .judgeTimeMicros = judged.replayEvent.judgeTimeMicros,
      .judgement = judged.replayEvent.judgement,
      .diffMicros = judged.replayEvent.diffMicros,
      .gauge = judged.replayEvent.gauge,
      .gaugeType = judged.replayEvent.gaugeType,
      .combo = judged.replayEvent.combo,
      .score = judged.replayEvent.score,
  };
  (void)created.presentation->applyReplayEvent(
      replay,
      makePlayfieldJudgeEventClock(replay.songTimeMicros, 0), true);
  (void)simulation.advanceTo(1'600'000, 1'600'000);

  const auto captured =
      created.presentation->captureVisualStateForTesting(
          {.serial = 90, .gameplayTimeMicros = 1'600'000});
  expect(captured.skinGameplayGraph.dynamic != nullptr &&
             *captured.skinGameplayGraph.dynamic ==
                 simulation.skinGameplayGraphState() &&
             captured.skinGameplayGraph.chart != nullptr &&
             captured.skinGameplayGraph.chart->normalDistribution[1][5] == 1,
         "replay and live simulation publish identical dynamic graph authority with shared static chart data");
}

void testReplayDuplicateTimestampUsesLiveLongNoteIdentityForJudgementCount() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.LnMode = 1;
  chart.Meta.TotalNotes = 1;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);

  // The live replay lookup keeps the last parser timeline for a lane/time
  // key. The preceding normal note is therefore not the replay's long head.
  auto *earlierTimeline = new bms_parser::TimeLine(8, false);
  earlierTimeline->Timing = 1'000;
  earlierTimeline->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(earlierTimeline);

  auto *headTimeline = new bms_parser::TimeLine(8, false);
  headTimeline->Timing = 1'000;
  auto *tailTimeline = new bms_parser::TimeLine(8, false);
  tailTimeline->Timing = 2'000;
  measure->TimeLines.push_back(headTimeline);
  measure->TimeLines.push_back(tailTimeline);
  auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav,
                                         bms_parser::LongNoteType::LongNote);
  auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav,
                                         bms_parser::LongNoteType::LongNote);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(1, head);
  tailTimeline->SetNote(1, tail);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "duplicate-timestamp replay adapter is created");
    return;
  }

  replay_video_export::ReplayJudgementAuthorityPlayback counters;
  const PlayfieldJudgeEventClock clock{};
  const ReplayEvent headEvent{.action = ReplayEventAction::Press,
                              .lane = 1,
                              .noteTimeMicros = 1'000,
                              .judgeTimeMicros = 1'000,
                              .judgement = PGreat};
  const ReplayEvent tailEvent{.action = ReplayEventAction::Release,
                              .lane = 1,
                              .noteTimeMicros = 2'000,
                              .judgeTimeMicros = 2'000,
                              .judgement = PGreat};
  if (created.presentation->applyReplayEvent(headEvent, clock, true)) {
    counters.recordApplied(headEvent);
  }
  if (created.presentation->applyReplayEvent(tailEvent, clock, true)) {
    counters.recordApplied(tailEvent);
  }

  expect(counters.judgementCounters().at(PGreat) == 1,
         "duplicate-timestamp replay lookup keeps the live long-note identity "
         "and does not double-count its press and release");
}

void testDetachedPartnerCannotReplaceActiveReplayPresentationIdentity() {
  bms_parser::Parser parser;
  std::atomic_bool cancelled = false;
  bms_parser::Chart *raw = nullptr;
  const std::string text = "#BPM 120\n#00051:0101\n";
  parser.Parse(std::vector<unsigned char>(text.begin(), text.end()),
               &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> parsed(raw);
  expect(parsed != nullptr, "legacy pair fixture parses");
  if (!parsed) return;
  // Preserve coverage of externally constructed legacy graphs independently
  // of the parser's new orphan-tail demotion policy.
  auto *timeline = parsed->Measures.front()->TimeLines.front();
  parsed->DetachedNotes.emplace_back(timeline->Notes[0]);
  timeline->SetNote(0, new bms_parser::Note(2));
  parsed->Meta.LnMode = 1;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(*parsed, settings, configuration, bga));
  expect(created.presentation != nullptr, "detached pair presentation is created");
  if (!created.presentation) return;
  const ReplayEvent normal{.action = ReplayEventAction::Press,
                            .lane = 0, .noteTimeMicros = 0,
                            .judgement = PGreat};
  expect(created.presentation->applyReplayEvent(normal, {}, true),
         "active normal judgement must not resolve to the detached classic head");
}

void testReplayDoublePlayJudgementsPreserveLaneIdentity() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 14;
  chart.Meta.Bpm = 120;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *timeline = new bms_parser::TimeLine(16, false);
  timeline->Timing = 1'000;
  measure->TimeLines.push_back(timeline);
  for (int lane : {0, 8, 15}) {
    timeline->SetNote(lane, new bms_parser::Note(bms_parser::Parser::NoWav));
  }
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  expect(created.presentation != nullptr, "DP replay presentation is created");
  if (!created.presentation) return;
  for (int lane : {0, 8, 15}) {
    const ReplayEvent event{.action = lane == 15 ? ReplayEventAction::Miss
                                               : ReplayEventAction::Press,
        .lane = lane, .noteTimeMicros = 1'000, .judgeTimeMicros = 1'000,
        .judgement = lane == 15 ? Poor : PGreat,
        .combo = lane == 15 ? 0 : lane + 1};
    expect(created.presentation->applyReplayEvent(
               event, {.visualTimeMicros = 2'000}, true),
           "DP replay hit or miss produces a judgement");
  }
  const auto state = created.presentation->captureVisualStateForTesting({});
  expect(state.lanes[1].lastJudgement.combo == 1 &&
             state.lanes[8].lastJudgement.combo == 9 &&
             state.lanes[15].lastJudgement.judgement == Poor &&
             state.lanes[15].lastJudgement.sequence == 3,
         "replay hits and scratch misses preserve independent DP lane events");
}

void testBuiltInReplayPresentationPreprocessesGhostsAndMisses() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = 1'000;
  measure->TimeLines.push_back(timeline);
  timeline->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));

  ReplayData replay;
  replay.events = {
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 1'000,
       .judgeTimeMicros = 1'010,
       .judgement = PGreat},
      {.action = ReplayEventAction::Miss,
       .lane = 1,
       .noteTimeMicros = 1'000,
       .judgeTimeMicros = 1'020,
       .judgement = Bad},
  };
  replay.touchSamples = {{.action = ReplayTouchAction::Down,
                          .fingerId = 9,
                          .songTimeMicros = 1'000,
                          .x = 0.25F,
                          .y = 0.75F}};
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  auto info = createInfo(chart, settings, configuration, bga);
  info.replayData = &replay;
  const auto created = ReplayPlayfieldPresentation::create(std::move(info));
  expect(created.presentation != nullptr &&
             created.presentation->builtInRenderer()
                     .replayGhostEventCountForTesting() == 1 &&
             created.presentation->builtInRenderer()
                     .replayMissMarkerCountForTesting() == 1,
         "built-in replay presentation receives ghost and miss-marker replay data");

  PlayfieldPresentationConfig ghostsDisabled;
  ghostsDisabled.replayGhostRenderingEnabled = false;
  auto disabledInfo = createInfo(chart, settings, ghostsDisabled, bga);
  disabledInfo.replayData = &replay;
  const auto disabled =
      ReplayPlayfieldPresentation::create(std::move(disabledInfo));
  expect(disabled.presentation != nullptr &&
             disabled.presentation->builtInRenderer()
                     .replayGhostEventCountForTesting() == 0 &&
             disabled.presentation->builtInRenderer()
                     .replayMissMarkerCountForTesting() == 0 &&
             disabled.presentation->builtInRenderer()
                     .replayTouchSampleCountForTesting() == 1,
         "disabled replay ghosts skip ghost and miss-marker preprocessing but retain touches");

  PlayfieldPresentationConfig hidden;
  hidden.touchVisualizationEnabled = false;
  auto hiddenInfo = createInfo(chart, settings, hidden, bga);
  hiddenInfo.replayData = &replay;
  const auto hiddenResult = ReplayPlayfieldPresentation::create(std::move(hiddenInfo));
  expect(hiddenResult.presentation &&
             hiddenResult.presentation->builtInRenderer()
                     .replayTouchSampleCountForTesting() == 0 &&
             hiddenResult.presentation->builtInRenderer()
                     .replayGhostEventCountForTesting() == 1,
         "hidden export touches skip the timeline without suppressing ghosts");
}

void testAppliedJudgeCarriesTheProvidedBgaClockIntoSnapshot() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "judge clock adapter is created");
    return;
  }
  const ReplayEvent event{.action = ReplayEventAction::Press,
                          .lane = 1,
                          .judgement = PGreat,
                          .combo = 0};
  expect(created.presentation->applyReplayEvent(
             event, {.songTimeMicros = 900,
                     .visualTimeMicros = 800,
                     .bgaTimeMicros = 700},
             true),
         "non-classic replay judge reports exporter-equivalent HUD application");
  RenderContext context;
  (void)created.presentation->renderFrame(context, {.serial = 1}, {});
  expect(bga.lastMissState.active &&
             bga.lastMissState.startedBgaMicros == 700,
         "the adapter stores the supplied judge BGA clock before frame snapshot");
}

void testMultiBadLeavesChargeTailForItsOwnMiss() {
  for (const auto type : {bms_parser::LongNoteType::LongNote,
                          bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    addLongNotePair(chart, type, 1, 1'000, 2'000);
    AppSettings settings;
    PlayfieldPresentationConfig configuration;
    TestBga bga;
    const auto created = ReplayPlayfieldPresentation::create(
        createInfo(chart, settings, configuration, bga));
    if (!created.presentation) { expect(false, "MultiBad replay adapter created"); return; }
    (void)created.presentation->applyReplayEvent(
        {.action = ReplayEventAction::MultiBad, .lane = 1,
         .noteTimeMicros = 1'000, .judgeTimeMicros = 900, .judgement = Bad}, {}, true);
    const auto state = created.presentation->captureVisualStateForTesting({});
    expect(state.notes.size() == 2 && state.notes[0].judged &&
               state.notes[1].judged == (type == bms_parser::LongNoteType::LongNote),
           "MultiBad consumes the paired tail only for classic LN");
  }
}

void testFinishReplayWaitsForLongNoteTail() {
  for (const auto type : {bms_parser::LongNoteType::LongNote,
                          bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    for (const auto action : {ReplayEventAction::Miss, ReplayEventAction::Release}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = 7;
      chart.Meta.TotalNotes = type == bms_parser::LongNoteType::LongNote ? 1 : 2;
      addLongNotePair(chart, type, 1, 1'000, 2'000);
      AppSettings settings;
      PlayfieldPresentationConfig configuration;
      TestBga bga;
      const auto created = ReplayPlayfieldPresentation::create(
          createInfo(chart, settings, configuration, bga));
      if (!created.presentation) { expect(false, "Finish tail replay adapter created"); return; }
      created.presentation->applyAuthorityUpdate({.completionCelebrationEligible = true});
      (void)created.presentation->applyReplayEvent(
          {.action = ReplayEventAction::Press, .lane = 1, .noteTimeMicros = 1'000,
           .songTimeMicros = 1'000, .judgeTimeMicros = 1'000, .judgement = PGreat},
          {1'000, 900, 1'000}, true);
      (void)created.presentation->applyReplayEvent(
          {.action = action, .lane = 1, .noteTimeMicros = 2'000,
           .songTimeMicros = 1'500, .judgeTimeMicros = 1'500, .judgement = Bad},
          {1'500, 1'400, 1'500}, true);
      const auto before = created.presentation->captureVisualStateForTesting(
          {.visualTimeMicros = 1'400, .gameplayTimeMicros = 1'500});
      expect(before.completionCelebration == completion_celebration::State{
                 completion_celebration::Achievement::Finish, 1'900} &&
                 before.clock.visualTimeMicros < before.completionCelebration.startMicros,
             "missed or early-released LN/CN/HCN schedules Finish at its authored tail");
      const auto after = created.presentation->captureVisualStateForTesting(
          {.visualTimeMicros = 1'900, .gameplayTimeMicros = 2'000});
      expect(after.completionCelebration == before.completionCelebration &&
                 after.score == before.score && after.combo == before.combo,
             "Finish reaches age zero at the tail without another replay event or score change");
    }
  }
}

void testLongTailMissPreservesExporterEndpointSemantics() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *headTimeline = new bms_parser::TimeLine(8, false);
  headTimeline->Timing = 1'000;
  auto *tailTimeline = new bms_parser::TimeLine(8, false);
  tailTimeline->Timing = 2'000;
  measure->TimeLines.push_back(headTimeline);
  measure->TimeLines.push_back(tailTimeline);
  auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav,
                                         bms_parser::LongNoteType::LongNote);
  auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav,
                                         bms_parser::LongNoteType::LongNote);
  head->Tail = tail;
  tail->Head = head;
  headTimeline->SetNote(1, head);
  tailTimeline->SetNote(1, tail);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "long-tail miss adapter is created");
    return;
  }
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 1'000,
       .judgeTimeMicros = 1'000,
       .judgement = PGreat},
      {}, true);
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Miss,
       .lane = 1,
       .noteTimeMicros = 2'000,
       .judgeTimeMicros = 1'500,
       .judgement = Bad},
      {}, true);
  const auto state = created.presentation->captureVisualStateForTesting({});
  expect(state.notes.size() == 2 && state.notes[0].judged &&
             state.notes[1].judged && !state.notes[0].longActive &&
             !state.notes[1].longActive && !state.notes[1].dead,
         "tail miss before its timing clears both holds without marking the tail dead");
}

void testChargeLongReleaseClearsBothEndpointsWithoutReactivation() {
  for (const auto type : {bms_parser::LongNoteType::ChargeNote,
                          bms_parser::LongNoteType::HellChargeNote}) {
    bms_parser::Chart chart;
    chart.Meta.KeyMode = 7;
    auto *measure = new bms_parser::Measure;
    chart.Measures.push_back(measure);
    auto *headTimeline = new bms_parser::TimeLine(8, false);
    headTimeline->Timing = 1'000;
    auto *tailTimeline = new bms_parser::TimeLine(8, false);
    tailTimeline->Timing = 2'000;
    measure->TimeLines.push_back(headTimeline);
    measure->TimeLines.push_back(tailTimeline);
    auto *head = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
    auto *tail = new bms_parser::LongNote(bms_parser::Parser::NoWav, type);
    head->Tail = tail;
    tail->Head = head;
    headTimeline->SetNote(1, head);
    tailTimeline->SetNote(1, tail);

    AppSettings settings;
    PlayfieldPresentationConfig configuration;
    TestBga bga;
    const auto created = ReplayPlayfieldPresentation::create(
        createInfo(chart, settings, configuration, bga));
    if (!created.presentation) {
      expect(false, "charge long-note adapter is created");
      continue;
    }
    (void)created.presentation->applyReplayEvent(
        {.action = ReplayEventAction::Press,
         .lane = 1,
         .noteTimeMicros = 1'000,
         .judgeTimeMicros = 1'000,
         .judgement = PGreat},
        {}, true);
    (void)created.presentation->applyReplayEvent(
        {.action = ReplayEventAction::Release,
         .lane = 1,
         .noteTimeMicros = 2'000,
         .judgeTimeMicros = 2'010,
         .judgement = PGreat},
        {}, true);
    const auto released =
        created.presentation->captureVisualStateForTesting({});
    expect(released.notes.size() == 2 && !released.notes[0].longActive &&
               !released.notes[1].longActive && released.notes[1].judged,
           "CN/HCN release clears both endpoints without reactivation");
  }
}

void testHcnBodyInputReprojectsBothEndpointStates() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  addLongNotePair(chart, bms_parser::LongNoteType::HellChargeNote, 1, 1'000,
                  3'000);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "HCN body-input replay adapter is created");
    return;
  }

  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 1'000,
       .songTimeMicros = 1'000,
       .judgeTimeMicros = 1'000,
       .judgement = PGreat},
      {}, true);
  const auto held = created.presentation->captureVisualStateForTesting(
      {.visualTimeMicros = 1'500});
  expect(held.notes.size() == 2 && held.notes[0].longReactive &&
             held.notes[1].longReactive && held.notes[0].longActive &&
             held.notes[1].longActive && !held.notes[0].longDamaged &&
             !held.notes[1].longDamaged,
         "accepted HCN head projects active reactive state to both endpoints");

  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Release,
       .lane = 1,
       .noteTimeMicros = 3'000,
       .songTimeMicros = 1'500,
       .judgeTimeMicros = 1'500,
       .judgement = None},
      {}, true);
  const auto released = created.presentation->captureVisualStateForTesting(
      {.visualTimeMicros = 1'500});
  expect(released.notes.size() == 2 && !released.notes[0].longReactive &&
             !released.notes[1].longReactive && !released.notes[0].longActive &&
             !released.notes[1].longActive && released.notes[0].longDamaged &&
             released.notes[1].longDamaged,
         "judgement-less HCN body release projects damage to both endpoints");

  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = -1,
       .songTimeMicros = 2'000,
       .judgeTimeMicros = 2'000,
       .judgement = None},
      {}, true);
  const auto recovered = created.presentation->captureVisualStateForTesting(
      {.visualTimeMicros = 2'000});
  expect(recovered.notes.size() == 2 && recovered.notes[0].longReactive &&
             recovered.notes[1].longReactive && recovered.notes[0].longActive &&
             recovered.notes[1].longActive && !recovered.notes[0].longDamaged &&
             !recovered.notes[1].longDamaged,
         "HCN body re-press projects reactive recovery to both endpoints");
}

void testMissedHcnHeadRecoversFromRecordedLanePress() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  addLongNotePair(chart, bms_parser::LongNoteType::HellChargeNote, 1, 1'000,
                  3'000);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "missed-head HCN replay adapter is created");
    return;
  }

  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Miss,
       .lane = 1,
       .noteTimeMicros = 1'000,
       .songTimeMicros = 1'100,
       .judgeTimeMicros = 1'100,
       .judgement = Poor},
      {}, true);
  const auto missed = created.presentation->captureVisualStateForTesting(
      {.visualTimeMicros = 1'100});
  expect(missed.notes.size() == 2 && !missed.notes[0].longReactive &&
             !missed.notes[1].longReactive && !missed.notes[0].longActive &&
             !missed.notes[1].longActive && missed.notes[0].longDamaged &&
             missed.notes[1].longDamaged,
         "missed HCN head projects damage to both endpoints");

  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = -1,
       .songTimeMicros = 1'500,
       .judgeTimeMicros = 1'500,
       .judgement = None},
      {}, true);
  const auto recovered = created.presentation->captureVisualStateForTesting(
      {.visualTimeMicros = 1'500});
  expect(recovered.notes.size() == 2 && recovered.notes[0].longReactive &&
             recovered.notes[1].longReactive && recovered.notes[0].longActive &&
             recovered.notes[1].longActive && !recovered.notes[0].longDamaged &&
             !recovered.notes[1].longDamaged,
         "recorded lane press recovers both endpoints after a missed HCN head");
}

void testMineReplayEventFindsLandmineSource() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = 3'000;
  timeline->SetLandmineNote(2, new bms_parser::LandmineNote(5.0F));
  measure->TimeLines.push_back(timeline);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "mine replay adapter is created");
    return;
  }
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Mine,
       .lane = 2,
       .noteTimeMicros = 3'000,
       .judgeTimeMicros = 3'010,
       .judgement = Bad},
      {}, true);
  const auto state = created.presentation->captureVisualStateForTesting({});
  expect(state.notes.size() == 1 && state.notes[0].judged &&
             state.notes[0].dead && state.notes[0].playedTimeMicros == 3'010,
         "mine replay event resolves the authored landmine visual source");
}

void testMaximumComboAdvancesOnlyWithAppliedReplayEvents() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "maximum-combo replay adapter is created");
    return;
  }
  replay_video_export::ReplayCourseMaximumComboPlayback courseMaximumCombo;
  expect(created.presentation->progressiveMaximumCombo() == 0 &&
             courseMaximumCombo.observe(*created.presentation) == 0,
         "course maximum combo starts at zero rather than the final result");
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .judgement = PGreat,
       .combo = 2},
      {}, true);
  expect(created.presentation->progressiveMaximumCombo() == 2 &&
             courseMaximumCombo.observe(*created.presentation) == 2,
         "maximum combo advances after the first applied judgement");
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .judgement = Great,
       .combo = 5},
      {}, true);
  expect(created.presentation->progressiveMaximumCombo() == 5 &&
             courseMaximumCombo.observe(*created.presentation) == 5,
         "maximum combo grows progressively per replay event");

  const auto nextStage = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!nextStage.presentation) {
    expect(false, "next course-stage replay adapter is created");
    return;
  }
  expect(courseMaximumCombo.observe(*nextStage.presentation) == 5,
         "course maximum combo carries into a new stage before its first event");
  (void)nextStage.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .judgement = Great,
       .combo = 3},
      {}, true);
  expect(courseMaximumCombo.observe(*nextStage.presentation) == 5,
         "a lower next-stage combo cannot reduce the progressive course maximum");
  (void)nextStage.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .judgement = Great,
       .combo = 8},
      {}, true);
  expect(courseMaximumCombo.observe(*nextStage.presentation) == 8,
         "the progressive course maximum advances in the next stage");
}

void testReplayAdapterMatchesEmptyPoorAndPmsPassedNotes() {
  for (const auto ruleset : {GameplayRuleset::Beatoraja, GameplayRuleset::LR2}) {
    for (const int keyMode : {5, 7, 9, 10, 14}) {
      bms_parser::Chart chart;
      chart.Meta.KeyMode = keyMode;
      chart.Meta.TotalNotes = 2;
      auto *measure = new bms_parser::Measure;
      chart.Measures.push_back(measure);
      auto *timeline = new bms_parser::TimeLine(18, false);
      timeline->Timing = 1'000;
      timeline->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
      measure->TimeLines.push_back(timeline);
      AppSettings settings;
      PlayfieldPresentationConfig configuration;
      TestBga bga;
      const auto created = ReplayPlayfieldPresentation::create(
          createInfo(chart, settings, configuration, bga));
      if (!created.presentation) { expect(false, "PMS replay adapter created"); return; }
      PlayfieldAuthorityUpdate authority;
      authority.gaugeRules.ruleset = ruleset;
      authority.completionCelebrationEligible = true;
      created.presentation->applyAuthorityUpdate(authority);
      (void)created.presentation->applyReplayEvent(
          {.action = ReplayEventAction::Press, .lane = 2,
           .judgement = PGreat, .combo = 1}, {}, true);
      (void)created.presentation->applyReplayEvent(
          {.action = ReplayEventAction::Press, .lane = 1,
           .noteTimeMicros = 1'000, .judgement = Kpoor}, {}, true);
      created.presentation->applyAuthorityUpdate(authority);
      auto state = created.presentation->captureVisualStateForTesting({});
      const bool breaks = ruleset == GameplayRuleset::Beatoraja &&
                          (keyMode == 5 || keyMode == 9 || keyMode == 10);
      expect(state.authority.stagePassedNotes == 1 &&
                 state.authority.stageCombo == (breaks ? 0 : 1),
             "empty POOR consumes no note and uses mode-specific combo policy");
      if (keyMode == 9 && ruleset == GameplayRuleset::Beatoraja) {
        (void)created.presentation->applyReplayEvent(
            {.action = ReplayEventAction::Press, .lane = 1,
             .noteTimeMicros = 1'000, .judgement = Bad}, {}, true);
        created.presentation->applyAuthorityUpdate(authority);
        state = created.presentation->captureVisualStateForTesting({});
        expect(state.authority.stagePassedNotes == 1 && !state.notes.front().judged,
               "PMS BAD preserves its unconsumed visual identity");
        expect(state.completionCelebration.achievement == completion_celebration::Achievement::None,
               "nonvanishing BAD must not trigger Finish before the note resolves");
        (void)created.presentation->applyReplayEvent(
            {.action = ReplayEventAction::Miss, .lane = 1,
             .noteTimeMicros = 1'000, .judgement = None}, {2'000, 1'950, 2'000}, true);
        created.presentation->applyAuthorityUpdate(authority);
        state = created.presentation->captureVisualStateForTesting({});
        expect(state.authority.stagePassedNotes == 2 && state.notes.front().judged,
               "suppressed PMS miss consumes its identity without another judgment");
        expect(state.completionCelebration == completion_celebration::State{
                   completion_celebration::Achievement::Finish, 1'950},
               "suppressed final miss triggers Finish on the replay visual clock");
      }
    }
  }
}

void testReplayAdapterCarriesStageFullComboAuthority() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *first = new bms_parser::TimeLine(8, false);
  first->Timing = 1'000;
  first->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(first);
  auto *second = new bms_parser::TimeLine(8, false);
  second->Timing = 2'000;
  second->SetNote(2, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(second);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "full-combo replay adapter is created");
    return;
  }
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 1,
       .noteTimeMicros = 1'000,
       .judgeTimeMicros = 1'000,
       .judgement = PGreat,
       .combo = 38},
      {.songTimeMicros = 1'000,
       .visualTimeMicros = 1'000,
       .bgaTimeMicros = 1'000},
      true);
  (void)created.presentation->applyReplayEvent(
      {.action = ReplayEventAction::Press,
       .lane = 2,
       .noteTimeMicros = 2'000,
       .judgeTimeMicros = 2'000,
       .judgement = PGreat,
       .combo = 39},
      {.songTimeMicros = 2'000,
       .visualTimeMicros = 2'000,
       .bgaTimeMicros = 2'000},
      true);
  created.presentation->applyAuthorityUpdate({.comboBreak = 0, .completionCelebrationEligible = true});
  const auto state = created.presentation->captureVisualStateForTesting({});
  expect(state.authority.stagePassedNotes == 2 &&
             state.authority.stageCombo == 2,
         "replay reducer retains stage-local full-combo authority instead of course combo");
  expect(state.completionCelebration.achievement == completion_celebration::Achievement::Max &&
             state.completionCelebration.startMicros == 2'000,
         "stage celebration uses local judgements despite the carried course combo");
}

void testAutoplayReplayReducerMatchesEffectiveScorableTotal() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  auto *measure = new bms_parser::Measure;
  chart.Measures.push_back(measure);
  auto *normalTimeline = new bms_parser::TimeLine(8, false);
  normalTimeline->Timing = 1'000;
  normalTimeline->SetNote(1, new bms_parser::Note(bms_parser::Parser::NoWav));
  measure->TimeLines.push_back(normalTimeline);
  addLongNotePair(chart, bms_parser::LongNoteType::ChargeNote, 2, 2'000,
                  3'000);
  addLongNotePair(chart, bms_parser::LongNoteType::HellChargeNote, 3, 4'000,
                  5'000);
  applyEffectiveLongNoteModeToChart(chart);
  const auto expected = buildPlayfieldChartVisualModel(chart, chart.Meta.LnMode)
                            .staticMetadata.totalNotes;
  const ReplayData replay = replay_autoplay::BuildReplayData(
      chart, GaugeType::Normal, GaugeAutoShiftMode::None);

  AppSettings settings;
  PlayfieldPresentationConfig configuration;
  TestBga bga;
  const auto created = ReplayPlayfieldPresentation::create(
      createInfo(chart, settings, configuration, bga));
  if (!created.presentation) {
    expect(false, "autoplay replay adapter is created");
    return;
  }
  for (const auto &event : replay.events) {
    (void)created.presentation->applyReplayEvent(
        event,
        {.songTimeMicros = event.songTimeMicros,
         .visualTimeMicros = event.songTimeMicros,
         .bgaTimeMicros = event.songTimeMicros},
        true);
  }
  created.presentation->applyAuthorityUpdate({.completionCelebrationEligible = true});
  const auto state = created.presentation->captureVisualStateForTesting({});
  expect(expected == 5 && chart.Meta.TotalNotes == expected &&
             state.authority.stagePassedNotes == expected &&
             state.score == replay.finalScore &&
             state.score == expected * 2,
         "autoplay export reduces normal, CN, and HCN endpoints to the same "
         "Beatoraja scorable total as the selected skin");
  expect(state.completionCelebration.achievement == completion_celebration::Achievement::Max &&
             state.completionCelebration.startMicros == 5'000,
         "autoplay CN/HCN completion waits for the last tail judgement");
}

void testReplayExportPreparesSavedLongNoteScoreMetadata() {
  bms_parser::Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 1;
  addLongNotePair(chart, bms_parser::LongNoteType::Undefined, 1, 1'000,
                  2'000);
  ReplayData replay;
  replay.chartMeta.LnMode = long_note_mode::kCnValue;

  replay_video_export::prepareReplayChartForExport(chart, replay);

  expect(chart.Meta.LnMode == long_note_mode::kCnValue &&
             chart.Meta.TotalNotes == 2 &&
             buildPlayfieldChartVisualModel(chart, chart.Meta.LnMode)
                     .staticMetadata.totalNotes == chart.Meta.TotalNotes,
         "direct replay export applies the saved long-note mode before the "
         "skin model and score reducer are created");
}

void testReplayChartMetadataAuthorityUsesMatchedLibraryRecord() {
  bms_parser::ChartMeta chartMeta;
  chartMeta.BmsPath = "/library/set/../set/replay-chart.bms";
  ChartMetaPathBatchReadOutcome records;
  records.status = ChartMetaPathBatchReadStatus::Loaded;
  records.records = {
      {.meta = {.BmsPath = "/library/other-chart.bms"},
       .hasDocument = false,
       .songReviewFavorite = 1},
      {.meta = {.BmsPath = "/library/set/replay-chart.bms"},
       .hasDocument = true,
       .songReviewFavorite = 9},
  };

  const auto authority = replay_video_export::projectReplayChartMetadataAuthority(
      chartMeta, records, true, true);
  expect(authority.songReviewFavorite == 9 && authority.chartHasDocument &&
             authority.stageFileAvailable && authority.backBmpAvailable,
         "replay export chart authority retains the matched SongReview, "
         "document, stage, and back-image facts");
}

void testParsedMineCountsSurvivePreparation() {
  for (const int overrideMode : {0, 1, 2, 3}) {
    const std::string input =
        "#BPM 120\n#000D1:01\n#000D6:02\n#00011:0001\n"
        "#00016:0001\n#00151:0101\n#00156:0101\n";
    std::vector<unsigned char> bytes(input.begin(), input.end());
    bms_parser::Parser parser;
    bms_parser::Chart *raw = nullptr;
    std::atomic_bool cancelled{false};
    parser.Parse(bytes, &raw, false, false, cancelled);
    std::unique_ptr<bms_parser::Chart> chart(raw);
    expect(chart && chart->Meta.TotalLandmineNotes == 2,
           "real parser stores two mines before effective-LN preparation");
    if (!chart) continue;
    applyEffectiveLongNoteModeToChart(*chart, overrideMode);
    expect(chart->Meta.TotalLandmineNotes == 2,
           "effective-LN recount retains parsed key and scratch mines");
    expect(chart->Meta.TotalScratchNotes == 1 &&
               chart->Meta.TotalNotes == (overrideMode >= 2 ? 6 : 4),
           "mines stay outside playable and scratch counters under LN overrides");

    auto *timeline = chart->Measures.front()->TimeLines.front();
    auto *mine = static_cast<bms_parser::LandmineNote *>(timeline->Notes[0]);
    expect(mine && mine->IsLandmineNote(), "first parsed lane contains a mine");
    if (!mine) continue;
    timeline->LandmineNotes[0] = mine;
    applyEffectiveLongNoteModeToChart(*chart, overrideMode);
    expect(chart->Meta.TotalLandmineNotes == 2,
           "a mine aliased by both containers is counted once");
    timeline->Notes[0] = nullptr;
    applyEffectiveLongNoteModeToChart(*chart, overrideMode);
    expect(chart->Meta.TotalLandmineNotes == 2,
           "a mine in the alternate container is still counted");
    // Keep just one owner for the parser timeline destructor.
  }
}

} // namespace

int main() {
  testParsedMineCountsSurvivePreparation();
  if (!SDL_Init(0)) {
    std::cerr << "FAIL: SDL timer initialization failed: " << SDL_GetError()
              << '\n';
    return 1;
  }
  bgfx::Init init;
  init.type = bgfx::RendererType::Metal;
  init.fallback = false;
  init.resolution.width = 0;
  init.resolution.height = 0;
  if (!bgfx::init(init)) {
    std::cerr << "FAIL: headless Metal initialization failed\n";
    SDL_Quit();
    return 1;
  }
  rendering::PosColorVertex::init();
  rendering::PosTexVertex::init();
  rendering::PosTexCoord0Vertex::init();
  testModelReplayGhostsRetainRawLanesAndTimelinePositions();
  testReplayGhostVisibleScrollRangeSharesBuiltInOrdering();
  testExportPixelSizesMapToLogicalGameplayBounds();
  testReplayExportConfigPreservesGameplayPresentationSettings();
  testReplayFrameAppliesConstantScrollWindowAndFade();
  testReplayExportConfigCarriesBpmGuide();
  testScratchlessReplayPresentationPolicy();
  testCourseNoSpeedReplayExportConfigOverridesProfileSettings();
  testReplayExportConfigUsesLaneRendererMainBpmTieRule();
  testReplayExportPersonalBestAuthorityUsesSavedBestReplay();
  testCourseReplayPacemakerTracksAppliedStageJudgements();
  testReplayPacemakerUsesConsumedPmsIdentities();
  testReplayExportJudgementAuthorityRetainsFastSlowCounters();
  testFirstExportFrameRefreshesPreparedRendererGeometry();
  testReplayGameplayFrameStateMirrorsLiveTimerAndStartClocks();
  testReplayGameplayGaugeAuthorityPreservesRecordedLowerBound();
  testReplayPacemakerStopsAtDetectedGaugeFailure();
  testReplayGameplayRuntimeAuthorityCarriesApplicationClocks();
  testReplayGameplayTargetOptionAuthorityUsesSourceDefault();
  testReplayGameplaySpeedUsesNoteDisplayClock();
  testReplayGameplayFailureAnimationStartsAtFailureClock();
  testReplayGameplayStatePlayDeadlineMatchesPinnedBmsPlayer();
  testReplayGameplayTransitionIgnoresChartTailAfterLastLaneNote();
  testReplayAudioTailDoesNotExtendGameplayFrames();
  testReplayLaneCoverResetIsOneFramePulseForNormalAndCoursePlayback();
  testReplayLaneCoverInitialStateUsesReplaySetup();
  testReplayLaneCoverPlaybackRetainsEveryCoalescedTransition();
  testReplayLaneCoverChangesUseBeatorajaHiSpeedTransitions();
  testUnsubmittedReplayFrameReleasesItsPreparedBga();
  testSelectedNormalPreflightAndDestructionUseRendererOwnership();
  testSelectedCourseStageCreationUsesExistingExportReservation();
  testNoSelectionKeepsOneAdapter();
  testSelectedFailureRetainsFactoryDiagnostic();
  testUnavailableSelectedSkinStopsBeforeAnyFrameWork();
  testRealNormalExportPreflightStopsAudioAndMp4Work();
  testRealCoursePreflightStopsAllMediaWorkForLaterSkinFailure();
  testSelectedCoursePreflightUsesNonWidescreenLogicalBounds();
  testSelectedReadySkinReceivesOneInitialSnapshotAndSubmitsSkinFrame();
  testSelectedSkinRuntimeFailureDoesNotSubmitBuiltIn();
  testClassicLongHeadSuppressesJudgeHudAndBgaMissClock();
  testChargeTimingSamplesAndMissFiltering();
  testAutoplayReplayDoesNotSampleTiming();
  testReplayGraphAuthorityMatchesTheGameplayProducer();
  testReplayDuplicateTimestampUsesLiveLongNoteIdentityForJudgementCount();
  testDetachedPartnerCannotReplaceActiveReplayPresentationIdentity();
  testReplayDoublePlayJudgementsPreserveLaneIdentity();
  testBuiltInReplayPresentationPreprocessesGhostsAndMisses();
  testAppliedJudgeCarriesTheProvidedBgaClockIntoSnapshot();
  testMultiBadLeavesChargeTailForItsOwnMiss();
  testLongTailMissPreservesExporterEndpointSemantics();
  testFinishReplayWaitsForLongNoteTail();
  testChargeLongReleaseClearsBothEndpointsWithoutReactivation();
  testHcnBodyInputReprojectsBothEndpointStates();
  testMissedHcnHeadRecoversFromRecordedLanePress();
  testMineReplayEventFindsLandmineSource();
  testMaximumComboAdvancesOnlyWithAppliedReplayEvents();
  testReplayAdapterMatchesEmptyPoorAndPmsPassedNotes();
  testReplayAdapterCarriesStageFullComboAuthority();
  testAutoplayReplayReducerMatchesEffectiveScorableTotal();
  testReplayExportPreparesSavedLongNoteScoreMetadata();
  testReplayChartMetadataAuthorityUsesMatchedLibraryRecord();
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::frame();
  bgfx::frame();
  bgfx::shutdown();
  SDL_Quit();
  if (failures != 0) {
    std::cerr << failures << " replay playfield presentation test(s) failed\n";
    return 1;
  }
  std::cout << "Replay playfield presentation tests passed\n";
  return 0;
}
