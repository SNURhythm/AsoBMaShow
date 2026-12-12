#include "DecideScene.h"

#include "play/GamePlayScene.h"
#include "SceneManager.h"

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "DecideTimeline.h"
#include "MusicSelectSoundRoots.h"
#include "../ArchiveFile.h"
#include "../audio/SkinSystemSoundService.h"
#include "../input/SDLPointerEvent.h"
#include "../music_select/MusicSelectInputBindingAdapter.h"
#include "../skin/ResultSkinConfiguration.h"
#include "../skin/beatoraja/BgfxSkinTextureDevice.h"
#include "../skin/beatoraja/LuaSkinApplicationAudioBackend.h"
#include "../skin/beatoraja/LuaSkinCurlHttpTransport.h"
#include "../skin/beatoraja/ResultSkinSession.h"
#include "../view/ImageView.h"

#include <unordered_map>
#include <unordered_set>
#endif

#include <utility>

namespace {

// The native selector can lend its cached chart. The other launch paths
// transfer ownership, including when the player cancels during Decide.
struct PreparedLaunch {
  std::unique_ptr<bms_parser::Chart> owned;
  bms_parser::Chart *chart;
  StartOptions options;

  std::unique_ptr<Scene> gameplay(ApplicationContext &context) {
    if (owned) {
      return std::make_unique<GamePlayScene>(context, std::move(owned),
                                             std::move(options));
    }
    return std::make_unique<GamePlayScene>(context, chart, std::move(options));
  }
};

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS

ResultSkinData decideData(ApplicationContext &context, const PreparedLaunch &launch) {
  const auto &options = launch.options;
  const auto &meta = launch.chart->Meta;
  ResultSkinData data{.state = nullptr, .meta = &meta, .context = &context};
  data.decide = true;
  data.playerName = context.profileManager.activeProfile().displayName;
  data.configuration = makeResultSkinConfiguration(context.settings);
  data.configuration->irAccountName = context.irAccountNameSnapshot();
  data.irOnline = !data.configuration->irAccountName.empty();
  data.tableName = options.tableName;
  data.tableLevel = options.tableLevel;
  data.chartMd5 = meta.MD5;
  data.chartSha256 = meta.SHA256;
  data.autoPlayResult = options.autoPlay;
  data.gaugeTypeOverride = options.gaugeType;
  const auto &replay = options.replayData;
  data.replayKeyMode = meta.KeyMode;
  data.replayRandomOption1P = replay::projectedBeatorajaReplayOptionIndex(
      (replay ? replay->playOption : options.playOption).value_or("NORMAL"));
  data.replayRandomOption2P = replay::projectedBeatorajaReplayOptionIndex(
      (replay ? replay->playOption2 : options.playOption2).value_or("NORMAL"));
  data.replayDoublePlayOption = options.doublePlayFlip ? 1 : 0;
  if (const auto &course = options.courseSession; course && !course->directoryAutoplay) {
    data.courseMode = true;
    data.courseTitle = course->courseName;
    data.courseTitles = course->beatorajaSkinStageTitles();
    data.courseStageIndex = course->currentIndex;
    data.courseStageCount = course->entries.size();
  }
  if (auto library = context.chartRepository.OpenSession()) {
    const std::array paths{meta.BmsPath};
    const auto records = library->SelectChartMetaByPaths(paths);
    if (records.status == ChartMetaPathBatchReadStatus::Loaded &&
        !records.records.empty()) {
      data.chartHasDocument = records.records.front().hasDocument;
      data.songReviewFavorite = records.records.front().songReviewFavorite;
    }
  }
  // Analyze the actual prepared #RANDOM branch and LN mode, without opening
  // the chart a second time or depending on a selector preview having run.
  auto model = buildPlayfieldChartVisualModel(
      *launch.chart, options.longNoteMode, resolveEffectiveGaugeTotal(options.ruleset, meta));
  data.gameplayGraph.chart = std::make_shared<const SkinGameplayChartGraphState>(
      std::move(model.skinGameplayGraph));
  return data;
}

void recordDiagnostic(ApplicationContext &context, const skin::SkinEntryId &entry,
                      const std::string &revision, const std::string &configuration,
                      skin::SkinDiagnostic diagnostic, std::uint64_t frame = 0) {
  if (!context.skinDiagnosticHistory) return;
  const auto line = diagnostic.source && diagnostic.source->line
      ? std::optional<std::uint32_t>(diagnostic.source->line) : std::nullopt;
  context.skinDiagnosticHistory->append({
      .entry = entry, .revisionDigest = revision,
      .configurationDigest = configuration,
      .phase = frame ? skin::SkinDiagnosticPhase::FrameFallback
                     : skin::SkinDiagnosticPhase::Session,
      .diagnostic = std::move(diagnostic), .luaLine = line,
      .frameSerial = frame ? std::optional(frame) : std::nullopt});
}

class DecideScene final : public Scene {
public:
  DecideScene(ApplicationContext &context, PreparedLaunch launch,
              skin::GameplaySkinActivationRequest request)
      : Scene(context), selector_(launch.options.returnScene
                                     ? launch.options.returnScene
                                     : context.sceneManager->currentScene),
        launch_(std::move(launch)), request_(std::move(request)),
        input_(context.inputProfile,
               musicSelectKeyLayoutForConfig(context.settings.skinMusicSelectInput)) {}

  bool locksOrientation() const override { return true; }
  bool pausesBackgroundTasksForPerformance() const override { return true; }

  void init() override {
    data_ = decideData(context, launch_);
    auto &activation = request_.activation;
    revision_ = activation.revision.revision().lowercaseSha256;
    configuration_ = activation.configurationDigest;
    entry_ = activation.entry;
    auto created = skin::ResultSkinSession::create(
        std::move(activation),
        {.expectedSkinType = 6, .profileId = request_.profileId,
         .storageRoots = *context.skinStorageRoots,
         .resourcePreparation = *context.skinResourcePreparationService,
         .initialData = data_,
         .textureDevice = std::make_shared<skin::BgfxSkinTextureDevice>(),
         .builtinImageReader = archive_file::readFileBounded,
         .builtinImageCache = &ImageView::sharedDecodedImageCache(),
         .builtinImageCacheKey = [](const auto &path) {
           return ImageView::chartImageCacheKey(fspath_to_path_t(path));
         },
         .audioBackend = skin::createLuaSkinApplicationAudioBackend(
             context.systemAudio(), [this] {
               return context.settings.audioVideo.audio.masterVolume;
             }, {}, context.skinLiveResourceCounters),
         .liveResourceCounters = context.skinLiveResourceCounters,
         .captureLegacyInputGeneration = [this] {
           return context.inputDeviceRegistry.legacyInputGeneration(
               rendering::render_width, rendering::render_height);
         },
         .safetyPolicy = skin::SkinSafetyPolicy(request_.safetyLevel),
         .httpTransport = skin::createLuaSkinProductionHttpTransport()});
    for (auto &diagnostic : created.diagnostics) {
      recordDiagnostic(context, entry_, revision_, configuration_, std::move(diagnostic));
    }
    session_ = std::move(created.session);
    if (!session_) return;
    timeline_ = DecideTimeline(session_->inputMillis(), session_->sceneMillis(),
                               session_->fadeoutMillis());
    inputSubscription_ = context.inputDeviceRegistry.subscribeInput(
        [this](const input::PhysicalInputEvent &event) { input_.consume(event); });
    deviceSubscription_ = context.inputDeviceRegistry.subscribeDevices(
        [this](const input::InputDeviceSnapshot &device) {
          if (!device.connected) input_.disconnectDevice(device.stableId);
        });
    const auto roots = openMusicSelectSoundRoots(
        context.settings.skinSelectSoundSetPath,
        context.settings.skinSelectSoundSetBookmark);
    sound_.emplace(roots.paths, musicSelectSkinSoundPlayback(context.systemAudio()));
    sound_->playDecide();
    started_ = SDL_GetTicks();
  }

  void onInputQueueOverflow() override {
    input_.reset();
    captures_.clear();
    enterHeld_ = escapeHeld_ = tap_ = false;
  }

  void onApplicationBackgroundChanged(bool background) override {
    onInputQueueOverflow();
    if (background) {
      if (!pausedAt_) pausedAt_ = SDL_GetTicks();
      sound_.reset();
    } else if (pausedAt_) {
      started_ += SDL_GetTicks() - *pausedAt_;
      pausedAt_.reset();
    }
  }

  EventHandleResult handleEvents(SDL_Event &event) override {
    if (!session_ || pausedAt_ || timeline_.fadeStartMicros() ||
        sdl_pointer_event::isTouchSynthesizedMouse(event) ||
        sdl_pointer_event::isMouseSynthesizedTouch(event)) return {};
    if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
        !event.key.repeat) {
      const auto key = event.key.key;
      const bool pressed = event.type == SDL_EVENT_KEY_DOWN;
      if (key == SDLK_RETURN || key == SDLK_KP_ENTER) enterHeld_ = pressed;
      if (key == SDLK_ESCAPE || key == SDLK_AC_BACK) escapeHeld_ = pressed;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      if (event.button.button == SDL_BUTTON_LEFT)
        pointer(sdl_pointer_event::kMouseFingerId, event.button.x, event.button.y, true);
    } else if (event.type == SDL_EVENT_MOUSE_MOTION) {
      pointer(sdl_pointer_event::kMouseFingerId, event.motion.x, event.motion.y, false);
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_LEFT) {
      captures_.erase(sdl_pointer_event::kMouseFingerId);
    } else if (event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION) {
      pointer(event.tfinger.fingerID, event.tfinger.x, event.tfinger.y,
              event.type == SDL_EVENT_FINGER_DOWN);
    } else if (event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) {
      captures_.erase(event.tfinger.fingerID);
    }
    return {};
  }

  void update(float) override {
    if (context.appInBackground.load() || pausedAt_) return;
    const auto &keys = input_.state();
    bool skip = std::exchange(tap_, false) || enterHeld_;
    for (std::size_t index : {0, 2, 4, 6}) {
      if (index < keys.keys.size()) skip |= keys.keys[index];
    }
    const bool cancel = escapeHeld_ || (keys.start && keys.select);
    elapsed_ = SDL_GetTicks() - started_;
    auto action = timeline_.advance(elapsed_, skip, cancel);
    input_.clearFrameEdges();
    // A broken skin must never hold a prepared chart indefinitely. Only
    // change scene in update, after the last render pass has unwound.
    if (!session_) {
      action = timeline_.cancelled() ? DecideTimeline::Action::Cancel
                                     : DecideTimeline::Action::Play;
    }
    if (action == DecideTimeline::Action::Cancel) {
      context.jukebox.stop();
      context.sceneManager->changeScene(selector_);
    } else if (action == DecideTimeline::Action::Play) {
      context.sceneManager->changeScene(launch_.gameplay(context));
    }
  }

  void renderScene() override {
    if (!session_) return;
    data_.decideStartInputMicros = timeline_.inputStartMicros();
    data_.decideFadeoutMicros = timeline_.fadeStartMicros();
    RenderContext renderContext(context.uiBatchRenderer);
    RenderContext::UiBatchScope batch(renderContext);
    const bool rendered = session_->render(renderContext, data_, ++frame_, elapsed_);
    for (auto &diagnostic : session_->takeLastDiagnostics()) {
      if (!reported_.insert(diagnostic.code).second) continue;
      recordDiagnostic(context, entry_, revision_, configuration_,
                       std::move(diagnostic), frame_);
    }
    if (!rendered) {
      session_.reset();
      return;
    }
    auto &audio = context.settings.audioVideo.audio;
    bool changed = false;
    for (const auto &write : session_->takeQueuedAudioVolumeWrites()) {
      float &volume = write.selector == 17 ? audio.masterVolume
                      : write.selector == 18 ? audio.keysoundVolume : audio.bgmVolume;
      if (volume != write.value) {
        volume = write.value;
        changed = true;
      }
    }
    if (changed) {
      (void)context.audioDeviceManager.apply(audio);
      (void)context.saveSettings();
    }
  }

  void cleanupScene() override {
    if (inputSubscription_) context.inputDeviceRegistry.unsubscribe(inputSubscription_);
    if (deviceSubscription_) context.inputDeviceRegistry.unsubscribe(deviceSubscription_);
    sound_.reset();
    session_.reset();
  }

private:
  void pointer(SDL_FingerID id, float x, float y, bool down) {
    UiLogicalPoint point;
    if (id == sdl_pointer_event::kMouseFingerId)
      rendering::screenToUi(x * rendering::widthScale, y * rendering::heightScale,
                            point.x, point.y);
    else
      rendering::normalizedToUi(x, y, point.x, point.y);
    session_->setPointerPosition(point);
    const auto micros = (SDL_GetTicks() - started_) * 1000;
    if (down) {
      PresentationUiHit hit;
      if (!session_->queuePointerDown(point, micros, &hit)) {
        // Desktop clicks belong to the skin. Touch-only devices also need
        // an Enter equivalent when the skin has no interactive control.
        if (id != sdl_pointer_event::kMouseFingerId) tap_ = true;
      } else if (hit.kind == PresentationUiControlKind::Slider ||
                 hit.kind == PresentationUiControlKind::LaneCover) {
        captures_.insert_or_assign(id, hit);
      }
    } else if (const auto it = captures_.find(id); it != captures_.end()) {
      (void)session_->queuePointerMove(it->second, point, micros);
    }
  }

  Scene *selector_;
  PreparedLaunch launch_;
  skin::GameplaySkinActivationRequest request_;
  MusicSelectInputBindingAdapter input_;
  std::unordered_map<SDL_FingerID, PresentationUiHit> captures_;
  std::unordered_set<std::string> reported_;
  std::uint64_t inputSubscription_ = 0, deviceSubscription_ = 0;
  skin::SkinEntryId entry_;
  std::string revision_, configuration_;
  ResultSkinData data_{};
  std::unique_ptr<skin::ResultSkinSession> session_;
  std::optional<skin::SkinSystemSoundService> sound_;
  DecideTimeline timeline_{0, 0, 0};
  Uint64 started_ = 0;
  std::optional<Uint64> pausedAt_;
  std::int64_t elapsed_ = 0;
  std::uint64_t frame_ = 0;
  bool enterHeld_ = false, escapeHeld_ = false, tap_ = false;
};
#endif

std::unique_ptr<Scene> selectedScene(ApplicationContext &context,
                                     PreparedLaunch launch) {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (context.settings.presentation().skin.selectedSkinEntries.contains(6) &&
      context.gameplaySkinLifecycle && context.skinStorageRoots &&
      context.skinResourcePreparationService && context.skinLiveResourceCounters) {
    auto acquired = context.gameplaySkinLifecycle->acquireForSkinType(6, false);
    if (acquired.request) {
      return std::make_unique<DecideScene>(
          context, std::move(launch), std::move(*acquired.request));
    }
    if (acquired.failure) {
      auto &failure = *acquired.failure;
      recordDiagnostic(context, failure.entry.value_or(skin::SkinEntryId{}),
                       failure.revisionDigest, failure.configurationDigest,
                       std::move(failure.diagnostic));
    }
  }
#endif
  return launch.gameplay(context);
}

} // namespace

std::unique_ptr<Scene> makeSelectedGameplayScene(
    ApplicationContext &context, std::unique_ptr<bms_parser::Chart> chart,
    StartOptions options) {
  auto *borrowed = chart.get();
  return selectedScene(context, {std::move(chart), borrowed, std::move(options)});
}

std::unique_ptr<Scene> makeSelectedGameplayScene(
    ApplicationContext &context, bms_parser::Chart *chart, StartOptions options) {
  std::unique_ptr<bms_parser::Chart> owned(options.ownsChart ? chart : nullptr);
  return selectedScene(context, {std::move(owned), chart, std::move(options)});
}
