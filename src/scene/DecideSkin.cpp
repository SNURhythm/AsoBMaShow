#include "DecideSkin.h"
#include "DecideLoadingOverlay.h"

#include "play/GamePlayScene.h"
#include "SceneManager.h"
#include "../music_select/MusicSelectBarManager.h"

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "DecideInput.h"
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

void updateDecideSong(ResultSkinData &data, const bms_parser::ChartMeta &meta,
                      const StartOptions &options) {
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
}

ResultSkinData decideData(ApplicationContext &context, const bms_parser::ChartMeta &meta,
                          const StartOptions &options) {
  ResultSkinData data{.state = nullptr, .meta = &meta, .context = &context};
  data.decide = true;
  data.playerName = context.profileManager.activeProfile().displayName;
  data.configuration = makeResultSkinConfiguration(context.settings);
  data.configuration->irAccountName = context.irAccountNameSnapshot();
  data.irOnline = !data.configuration->irAccountName.empty();
  updateDecideSong(data, meta, options);
  if (auto library = context.chartRepository.OpenSession()) {
    const std::array paths{meta.BmsPath};
    const auto records = library->SelectChartMetaByPaths(paths);
    if (records.status == ChartMetaPathBatchReadStatus::Loaded &&
        !records.records.empty()) {
      data.chartHasDocument = records.records.front().hasDocument;
      data.songReviewFavorite = records.records.front().songReviewFavorite;
    }
  }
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

class SelectedDecideSkin final : public DecideSkin {
public:
  SelectedDecideSkin(ApplicationContext &context, const bms_parser::ChartMeta &meta)
      : context(context), meta_(meta), input_(context.inputProfile,
            musicSelectKeyLayoutForConfig(context.settings.skinMusicSelectInput)) {}

  // Complete the basic object before registering callbacks that capture this.
  // If setup throws, the delegating constructor runs our unsubscribe logic.
  SelectedDecideSkin(ApplicationContext &context, const bms_parser::ChartMeta &meta,
                     const StartOptions &options,
                     std::optional<skin::GameplaySkinActivationRequest> request)
      : SelectedDecideSkin(context, meta) {
    if (!request) return;
    data_ = decideData(context, meta_, options);
    auto &activation = request->activation;
    revision_ = activation.revision.revision().lowercaseSha256;
    configuration_ = activation.configurationDigest;
    entry_ = activation.entry;
    auto created = skin::ResultSkinSession::create(
        std::move(activation),
        {.expectedSkinType = 6, .profileId = request->profileId,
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
               return this->context.settings.audioVideo.audio.masterVolume;
             }, {}, context.skinLiveResourceCounters),
         .liveResourceCounters = context.skinLiveResourceCounters,
         .captureLegacyInputGeneration = [this] {
           return this->context.inputDeviceRegistry.legacyInputGeneration(
               rendering::render_width, rendering::render_height);
         },
         .safetyPolicy = skin::SkinSafetyPolicy(request->safetyLevel),
         .httpTransport = skin::createLuaSkinProductionHttpTransport()});
    for (auto &diagnostic : created.diagnostics) {
      recordDiagnostic(context, entry_, revision_, configuration_, std::move(diagnostic));
    }
    session_ = std::move(created.session);
    if (!session_) return;
    timeline_ = DecideTimeline(session_->inputMillis(), session_->sceneMillis(),
                               session_->fadeoutMillis());
    inputSubscription_ = context.inputDeviceRegistry.subscribeInput(
        [this](const input::PhysicalInputEvent &event) {
          input_.consume(event);
          decideInput_.observeChord(input_.state());
        });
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

  void prepared(const bms_parser::Chart &chart, const StartOptions &options) override {
    if (!session_) return;
    // The worker has handed off its final #RANDOM branch and lane options.
    // Keep the same Lua instance and timer origin while updating the song.
    meta_ = chart.Meta;
    updateDecideSong(data_, meta_, options);
    if (!session_->refreshDecideResources(data_)) {
      reportDiagnostics();
      session_.reset();
      return;
    }
    auto model = buildPlayfieldChartVisualModel(
        chart, options.longNoteMode, resolveEffectiveGaugeTotal(options.ruleset, meta_));
    data_.gameplayGraph.chart = std::make_shared<const SkinGameplayChartGraphState>(
        std::move(model.skinGameplayGraph));
  }

  void resetInput() override {
    input_.reset();
    captures_.clear();
    decideInput_ = {};
  }

  void backgroundChanged(bool background) override {
    resetInput();
    if (background) {
      if (!pausedAt_) pausedAt_ = SDL_GetTicks();
      if (session_) session_->suspendAudio();
      sound_.reset();
    } else if (pausedAt_) {
      started_ += SDL_GetTicks() - *pausedAt_;
      pausedAt_.reset();
      if (session_) session_->resumeAudio();
    }
  }

  void handleEvent(SDL_Event &event) override {
    if (!session_ || pausedAt_ || timeline_.fadeStartMicros() ||
        sdl_pointer_event::isTouchSynthesizedMouse(event) ||
        sdl_pointer_event::isMouseSynthesizedTouch(event)) return;
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
      decideInput_.handleKey(event.key);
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
  }

  DecideTimeline::Action advance(bool ready) override {
    using Action = DecideTimeline::Action;
    if (context.appInBackground.load() || pausedAt_) return Action::Wait;
    if (!session_) {
      if (timeline_.cancelled()) return Action::Cancel;
      return ready ? Action::Play : Action::Wait;
    }
    const auto [skip, cancel] = decideInput_.takeFrame(input_.state());
    elapsed_ = SDL_GetTicks() - started_;
    input_.clearFrameEdges();
    return timeline_.advance(elapsed_, skip, cancel, ready);
  }

  void render(RenderContext &renderContext) override {
    if (!session_) return;
    data_.decideStartInputMicros = timeline_.inputStartMicros();
    data_.decideFadeoutMicros = timeline_.fadeStartMicros();
    const bool rendered = session_->render(renderContext, data_, ++frame_, elapsed_);
    reportDiagnostics();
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
      (void)context.audioDeviceManager.applyMixer(audio);
      (void)context.saveSettings();
    }
  }

  ~SelectedDecideSkin() override {
    if (inputSubscription_) context.inputDeviceRegistry.unsubscribe(inputSubscription_);
    if (deviceSubscription_) context.inputDeviceRegistry.unsubscribe(deviceSubscription_);
    sound_.reset();
    session_.reset();
  }

private:
  void reportDiagnostics() {
    for (auto &diagnostic : session_->takeLastDiagnostics()) {
      if (!reported_.insert(diagnostic.code).second) continue;
      recordDiagnostic(context, entry_, revision_, configuration_,
                       std::move(diagnostic), frame_);
    }
  }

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
        if (id != sdl_pointer_event::kMouseFingerId) decideInput_.tap();
      } else if (hit.kind == PresentationUiControlKind::Slider ||
                 hit.kind == PresentationUiControlKind::LaneCover) {
        captures_.insert_or_assign(id, hit);
      }
    } else if (const auto it = captures_.find(id); it != captures_.end()) {
      (void)session_->queuePointerMove(it->second, point, micros);
    }
  }

  ApplicationContext &context;
  bms_parser::ChartMeta meta_;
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
  DecideInput decideInput_;
};
#endif

void handoff(ApplicationContext &context, DecideLoadingOverlay *overlay,
             PreparedLaunch launch) {
  if (overlay && overlay->skin()) {
    overlay->skin()->prepared(*launch.chart, launch.options);
    overlay->whenReady([&context, pending = std::make_shared<PreparedLaunch>(
                            std::move(launch))] {
      context.sceneManager->changeScene(pending->gameplay(context), true);
    });
    return;
  }
  context.sceneManager->changeScene(launch.gameplay(context), true);
}

} // namespace

bool showSelectedDecide(ApplicationContext &context, DecideLoadingOverlay *overlay,
                        const bms_parser::ChartMeta &meta, const StartOptions &options,
                        const std::function<void()> &beforeShow) {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!overlay || !context.settings.presentation().skin.selectedSkinEntries.contains(6))
    return false;
  if (overlay->skin()) return true; // Preload fallback keeps the same clock.
  if (beforeShow) beforeShow();
  skin::GameplaySkinAcquisition acquired;
  if (context.gameplaySkinLifecycle && context.skinStorageRoots &&
      context.skinResourcePreparationService && context.skinLiveResourceCounters) {
    acquired = context.gameplaySkinLifecycle->acquireForSkinType(6, false);
    if (acquired.failure) {
      auto &failure = *acquired.failure;
      recordDiagnostic(context, failure.entry.value_or(skin::SkinEntryId{}),
                       failure.revisionDigest, failure.configurationDigest,
                       std::move(failure.diagnostic));
    }
  }
  // Even on acquisition or setup failure, keep input blocked and skip the built-in
  // panel. A missing session hands off immediately once loading finishes.
  std::unique_ptr<SelectedDecideSkin> selected;
  try {
    selected = std::make_unique<SelectedDecideSkin>(
        context, meta, options, std::move(acquired.request));
  } catch (...) {
    recordDiagnostic(context, context.settings.presentation().skin.selectedSkinEntries.at(6),
                     {}, {}, {.code = "skin.decide.setup_failed",
                              .message = "Decide skin setup failed."});
    selected = std::make_unique<SelectedDecideSkin>(context, meta);
  }
  overlay->showSkin(std::move(selected));
  return true;
#else
  return false;
#endif
}

StartOptions replayDecideOptions(const ScoreProvenance &recorded) {
  return {.gaugeType = recorded.gaugeType,
          .playOption = recorded.player1.option,
          .playOption2 = recorded.player2.option,
          .doublePlayFlip = recorded.doublePlayFlip};
}

void showCourseReplayDecide(ApplicationContext &context, DecideLoadingOverlay *overlay,
                            std::span<const ChartMetaRecord> charts,
                            const result_persistence::ModernCourseResult &result,
                            const MusicSelectTableContext *table,
                            const std::function<void()> &beforeShow) {
  if (charts.empty() || !context.settings.presentation().skin.selectedSkinEntries.contains(6))
    return;
  // Course replay loading supplies the authoritative session later. The
  // title and stage names must already be available to the skin's header.
  auto course = std::make_shared<CoursePlaySession>();
  course->courseName = result.courseName;
  course->entries.reserve(charts.size());
  for (const auto &chart : charts) course->entries.push_back({.meta = chart.meta});
  auto options = replayDecideOptions(result.provenance);
  if (table) {
    options.tableName = table->name;
    options.tableLevel = table->level;
  }
  options.courseSession = std::move(course);
  showSelectedDecide(context, overlay, charts.front().meta, options, beforeShow);
}

void startPreparedGameplay(ApplicationContext &context, DecideLoadingOverlay *overlay,
                           std::unique_ptr<bms_parser::Chart> chart, StartOptions options) {
  auto *borrowed = chart.get();
  handoff(context, overlay, {std::move(chart), borrowed, std::move(options)});
}

void startPreparedGameplay(ApplicationContext &context, DecideLoadingOverlay *overlay,
                           bms_parser::Chart *chart, StartOptions options) {
  std::unique_ptr<bms_parser::Chart> owned(options.ownsChart ? chart : nullptr);
  handoff(context, overlay, {std::move(owned), chart, std::move(options)});
}
