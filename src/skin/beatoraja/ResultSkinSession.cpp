#include "ResultSkinSession.h"

#include "BeatorajaTargetPropertyNames.h"

#include "BgfxSkinTextureDevice.h"
#include "GameplaySkinSourceFormat.h"
#include "LuaJValueCoercion.h"
#include "LuaSkinFileSystem.h"
#include "LuaSkinHostModules.h"
#include "PlaySkinViewport.h"
#include "../SkinTargetTraits.h"
#include "../../rendering/SkinQuadBatchRenderer.h"
#include "../../rendering/common.h"
#include "../../view/ImageFileDecoder.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <string>
#include <vector>

namespace skin {
namespace {

class SuppressExternalActions final {
public:
  explicit SuppressExternalActions(LuaSkinRuntime *runtime) noexcept
      : runtime_(runtime),
        previous_(runtime && runtime->setExternalActionsEnabled(false)) {}
  ~SuppressExternalActions() {
    if (runtime_) (void)runtime_->setExternalActionsEnabled(previous_);
  }
private:
  LuaSkinRuntime *runtime_;
  bool previous_;
};

class DeterministicResultGaugeRandomSource final
    : public ISkinGaugeRandomSource {
public:
  explicit DeterministicResultGaugeRandomSource(std::uint64_t seed) noexcept
      : seed_(seed) {}

  std::optional<std::uint32_t>
  next(SkinObjectId object, std::uint64_t animationEpoch,
       std::uint32_t exclusiveUpperBound) override {
    if (exclusiveUpperBound == 0) return std::nullopt;
    std::uint64_t value = seed_ ^ (static_cast<std::uint64_t>(object) << 32U) ^
                          animationEpoch;
    value += 0x9e3779b97f4a7c15ULL;
    value = (value ^ (value >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    value = (value ^ (value >> 27U)) * 0x94d049bb133111ebULL;
    value ^= value >> 31U;
    return static_cast<std::uint32_t>(value % exclusiveUpperBound);
  }

private:
  std::uint64_t seed_ = 0;
};

std::uint64_t resultGaugeRandomSeed(const SkinEntryId &entry) noexcept {
  std::uint64_t seed = 1469598103934665603ULL;
  const auto append = [&seed](std::string_view text) {
    for (const unsigned char byte : text) {
      seed ^= byte;
      seed *= 1099511628211ULL;
    }
  };
  append(entry.package.directoryName);
  append(entry.package.collisionKey);
  append(entry.packageRelativePath);
  return seed;
}

SkinDiagnostic failure(std::string code, std::string message,
                       std::string path = {}) {
  return {.code = std::move(code), .message = std::move(message),
          .virtualPath = std::move(path), .severity = DiagnosticSeverity::Error};
}

std::optional<int>
resultFloatWriterSelector(const SkinBuiltinPropertySelector &selector) {
  if (const auto *value = std::get_if<int>(&selector.value)) {
    return *value;
  }
  const auto *name = std::get_if<std::string>(&selector.value);
  if (name == nullptr) {
    return std::nullopt;
  }
  if (*name == "ranking_position") return 8;
  if (*name == "mastervolume") return 17;
  if (*name == "keyvolume") return 18;
  if (*name == "bgmvolume") return 19;
  if (*name == "practice_position") return 20;
  return std::nullopt;
}

bool hasErrors(const std::vector<SkinDiagnostic> &diagnostics) {
  return std::ranges::any_of(diagnostics, [](const auto &diagnostic) {
    return diagnostic.severity == DiagnosticSeverity::Error;
  });
}

void appendRuntimeString(std::vector<std::string> &strings,
                         std::string_view value) {
  if (!value.empty() && std::ranges::find(strings, value) == strings.end()) {
    strings.emplace_back(value);
  }
}

std::vector<std::string> resultRuntimeStrings(const ResultSkinData &data) {
  std::vector<std::string> strings;
  if (data.meta != nullptr) {
    appendRuntimeString(strings, data.meta->Title);
    appendRuntimeString(strings, data.meta->SubTitle);
    appendRuntimeString(strings, data.meta->Artist);
    appendRuntimeString(strings, data.meta->SubArtist);
    appendRuntimeString(strings, data.meta->Genre);
    appendRuntimeString(strings, data.meta->MD5);
    appendRuntimeString(strings, data.meta->SHA256);
    if (!data.courseTitle.empty()) {
      appendRuntimeString(strings, data.courseTitle);
    } else if (!data.meta->SubTitle.empty()) {
      appendRuntimeString(strings, data.meta->Title + " " +
                                       data.meta->SubTitle);
    }
    if (!data.meta->SubArtist.empty()) {
      appendRuntimeString(strings, data.meta->Artist + " " +
                                       data.meta->SubArtist);
    }
  }
  if (data.presentation != nullptr) {
    appendRuntimeString(strings, data.presentation->title);
    if (data.presentation->artist) {
      appendRuntimeString(strings, *data.presentation->artist);
    }
    if (data.presentation->difficulty) {
      appendRuntimeString(strings, *data.presentation->difficulty);
    }
    if (data.presentation->playtype) {
      appendRuntimeString(strings, *data.presentation->playtype);
    }
  }
  for (const auto *value : {&data.playerName, &data.tableName, &data.tableLevel,
                            &data.playModeLabel, &data.laneOrderLabel,
                            &data.difficultyLabel, &data.skinName,
                            &data.skinAuthor, &data.courseTitle}) {
    appendRuntimeString(strings, *value);
  }
  appendRuntimeString(strings,
                      data.pacemaker ? data.pacemaker->label : "");
  appendRuntimeString(strings, data.chartMd5);
  appendRuntimeString(strings, data.chartSha256);
  appendRuntimeString(strings, ASOBMASHOW_APPLICATION_VERSION);
  appendRuntimeString(strings, data.tableLevel + data.tableName);
  if (data.configuration) {
    for (const auto *value : {&data.configuration->modeFilterName,
                              &data.configuration->sortId,
                              &data.configuration->difficultyFilterName,
                              &data.configuration->chartReplicationMode,
                              &data.configuration->irName,
                              &data.configuration->irAccountName}) {
      appendRuntimeString(strings, *value);
    }
    for (const auto &name : beatorajaTargetNeighbourNames(
             data.configuration->skinTargetId,
             data.configuration->skinTargetList)) {
      appendRuntimeString(strings, name);
    }
  }
  for (const auto &title : data.courseTitles) appendRuntimeString(strings, title);
  const auto rankingBegin = static_cast<std::size_t>(std::max(
      0, data.irRankingOffset - data.irRankingEntryStart));
  for (std::size_t index = rankingBegin;
       index < data.irRankingEntries.size() && index - rankingBegin < 10; ++index) {
    appendRuntimeString(strings, data.irRankingEntries[index].playerName);
  }
  return strings;
}

std::map<int, std::filesystem::path>
resultBuiltinImagePaths(const ResultSkinData &data) {
  std::map<int, std::filesystem::path> paths;
  if (data.meta == nullptr) return paths;
  const std::filesystem::path directory =
      !data.meta->BmsPath.empty() ? data.meta->BmsPath.parent_path()
                                  : data.meta->Folder;
  const auto add = [&paths, &directory](int reference,
                                        const std::filesystem::path &declared) {
    if (!declared.empty()) paths.emplace(reference, (directory / declared).lexically_normal());
  };
  add(100, data.meta->StageFile);
  add(101, data.meta->BackBmp);
  add(102, data.meta->Banner);
  return paths;
}

std::optional<image_decode::DecodedImageData> probeDecideArtwork(
    const auto &context, const std::filesystem::path &path) {
  if (context.stop.stop_requested()) return std::nullopt;
  const auto options = skinChartImageDecodeOptions(context.stop);
  std::optional<image_decode::DecodedImageData> pixels;
  std::string cacheKey;
  if (context.builtinImageCache && context.builtinImageCacheKey) {
    cacheKey = context.builtinImageCacheKey(path);
    if (auto cached = context.builtinImageCache->get(cacheKey)) {
      pixels = image_decode::resizeDecodedImage(*cached, options);
    }
  }
  if (!pixels && context.builtinImageReader) {
    std::vector<unsigned char> bytes;
    std::string error;
    if (context.builtinImageReader(path, bytes, options.maximumEncodedBytes,
                                   &error, context.stop) &&
        bytes.size() <= options.maximumEncodedBytes) {
      pixels = image_decode::decodeImageMemory(std::as_bytes(std::span(bytes)), options);
      if (pixels && !cacheKey.empty()) context.builtinImageCache->put(cacheKey, *pixels);
    }
  }
  if (!pixels || !skinResourceDimensionsAllowed(pixels->width, pixels->height,
                                                pixels->byteSize(), context.safetyPolicy)) {
    return std::nullopt;
  }
  return pixels;
}

class LuaFrameStateBinding final {
public:
  LuaFrameStateBinding(LuaSkinRuntime *runtime, ISkinFrameState *state,
                       LuaSkinEventExecutor executor = {})
      : runtime_(runtime) {
    if (runtime_ != nullptr) {
      runtime_->setFrameState(state);
      runtime_->setEventExecutor(executor);
    }
  }
  ~LuaFrameStateBinding() {
    if (runtime_ != nullptr) {
      runtime_->setEventExecutor({});
      runtime_->setFrameState(nullptr);
    }
  }

private:
  LuaSkinRuntime *runtime_ = nullptr;
};

} // namespace

bool resultSkinInputAvailable(int inputMillis, long long eventMicros) noexcept {
  const long long thresholdMicros =
      static_cast<long long>(std::max(0, inputMillis)) * 1'000;
  return std::max(0LL, eventMicros) >= thresholdMicros;
}

ResultSkinSession::ResultSkinSession(
    SkinRevisionLease revision, SkinEntryId entry,
    ValidatedBeatorajaSkinModel model, BeatorajaSkinConfiguration configuration,
    std::unique_ptr<LuaSkinRuntime> runtime,
    std::unique_ptr<SkinResourceCatalog> resources,
    std::unique_ptr<SkinMovieCatalog> movies, SkinProfileId profileId,
    SkinStorageRoots storageRoots,
    SkinResourcePreparationService &resourcePreparation,
    std::shared_ptr<SkinTextureDevice> textureDevice,
    SkinBuiltinImageReader builtinImageReader,
    std::shared_ptr<SkinLiveResourceCounters> liveResourceCounters,
    SkinSafetyPolicy safetyPolicy,
    ViewportSettings viewportSettings,
    std::vector<std::string> preparedRuntimeStrings)
    : revision_(std::move(revision)), entry_(std::move(entry)),
      model_(std::move(model)), configuration_(std::move(configuration)),
      runtime_(std::move(runtime)), resources_(std::move(resources)),
      movies_(std::move(movies)), profileId_(std::move(profileId)),
      storageRoots_(std::move(storageRoots)),
      resourcePreparation_(&resourcePreparation),
      textureDevice_(std::move(textureDevice)),
      builtinImageReader_(std::move(builtinImageReader)),
      liveResourceCounters_(std::move(liveResourceCounters)),
      gaugeRandom_(std::make_unique<DeterministicResultGaugeRandomSource>(
          resultGaugeRandomSeed(entry_))),
      safetyPolicy_(safetyPolicy), viewportSettings_(viewportSettings),
      preparedRuntimeStrings_(std::move(preparedRuntimeStrings)),
      quadRenderer_(std::make_unique<rendering::SkinQuadBatchRenderer>()) {
  for (std::size_t index = 0; index < model_.model.customEvents.size(); ++index) {
    customEventLastDefinitionIndexes_.insert_or_assign(
        model_.model.customEvents[index].id, index);
  }
  for (std::size_t index = 0; index < model_.model.customTimers.size(); ++index) {
    customTimerLastDefinitionIndexes_.insert_or_assign(
        model_.model.customTimers[index].id, index);
  }
}

void ResultSkinSession::setPointerPosition(UiLogicalPoint point) noexcept {
  if (std::isfinite(point.x) && std::isfinite(point.y)) {
    pointerUiPosition_ = point;
  }
}

ResultSkinSession::~ResultSkinSession() = default;

void ResultSkinSession::suspendAudio() noexcept {
  if (runtime_) runtime_->suspendAudio();
}

void ResultSkinSession::resumeAudio() noexcept {
  if (runtime_) runtime_->resumeAudio();
}

ResultSkinSessionCreateResult ResultSkinSession::create(
    ValidatedSkinActivation activation, ResultSkinSessionContext context) {
  ResultSkinSessionCreateResult result;
  if (!context.liveResourceCounters || !context.textureDevice ||
      activation.entry.package != activation.revision.revision().package) {
    result.diagnostics.push_back(failure(
        "skin.result_session.context_invalid",
        "Result skin session services or activation identity are invalid."));
    return result;
  }
  const auto format = gameplaySkinSourceFormatForPath(
      activation.entry.packageRelativePath);
  if (!format) {
    result.diagnostics.push_back(failure("skin.document.source_unsupported",
        "Result skin entry has an unsupported source extension.",
        activation.entry.packageRelativePath));
    return result;
  }
  try {
    const auto revision = activation.revision.readView();
    auto resourceFiles = LuaSkinFileSystem::create(
        {.revision = revision, .entry = activation.entry,
         .storageRoots = context.storageRoots, .profileId = context.profileId,
         .safetyPolicy = context.safetyPolicy});
    if (!resourceFiles.fileSystem) {
      result.diagnostics.push_back(failure("skin.document.filesystem_create_failed",
          resourceFiles.failure ? resourceFiles.failure->message
                                : "Result skin filesystem could not be created."));
      return result;
    }
    std::unique_ptr<LuaSkinFileSystem> luaFiles;
    if (*format == GameplaySkinSourceFormat::Lua ||
        *format == GameplaySkinSourceFormat::Json) {
      auto created = LuaSkinFileSystem::create(
          {.revision = revision, .entry = activation.entry,
           .storageRoots = context.storageRoots, .profileId = context.profileId,
           .allowDataWrites = true, .safetyPolicy = context.safetyPolicy});
      if (!created.fileSystem) {
        result.diagnostics.push_back(failure("skin_lua_filesystem_create_failed",
            created.failure ? created.failure->message
                            : "Result Lua filesystem could not be created."));
        return result;
      }
      luaFiles = std::move(created.fileSystem);
    }
    std::vector<ResultSkinAudioVolumeWrite> initialAudioVolumeWrites;
    auto artworkPaths = resultBuiltinImagePaths(context.initialData);
    std::map<int, std::optional<image_decode::DecodedImageData>> probed;
    std::function<bool(int)> artworkProbe;
    std::optional<ResultSkinStateBridge> decideState;
    if (context.initialData.decide) {
      // MusicDecide has chart artwork before Lua and LR2 choose their
      // branches. Probe on demand, including failures, at most once per ID.
      artworkProbe = [&](int reference) {
        auto [found, first] = probed.try_emplace(reference);
        const auto path = artworkPaths.find(reference);
        if (first && path != artworkPaths.end()) {
          found->second = probeDecideArtwork(context, path->second);
        }
        return found->second.has_value();
      };
      decideState.emplace(context.initialData, 1, 0);
      decideState->setArtworkProbe(artworkProbe);
    }
    GameplaySkinDocumentLoader loader;
    auto loaded = loader.load(
        {.sourceFormat = *format, .entry = activation.entry,
         .documentFileSystem = *resourceFiles.fileSystem,
         .luaFileSystem = std::move(luaFiles),
         .luaHttpTransport = std::move(context.httpTransport),
         .luaAudioBackend = std::move(context.audioBackend),
         .desiredSettings = &activation.reconciledSettings,
         .expectedConfigurationDigest = activation.configurationDigest,
         .luaPurpose = LuaRuntimePurpose::Gameplay,
         .loadHeaderLua = [&context, &decideState](LuaSkinRuntime &runtime) {
           if (context.captureLegacyInputGeneration) {
             runtime.setLegacyInputGeneration(context.captureLegacyInputGeneration());
           }
           if (decideState) return runtime.loadHeader(&*decideState);
           ResultSkinStateBridge bridge(context.initialData, 1, 0);
           return runtime.loadHeader(&bridge);
         },
         .loadConfiguredLua = [&context, &initialAudioVolumeWrites, &artworkProbe](
                                  LuaSkinRuntime &runtime,
                                  const BeatorajaSkinConfiguration &configuration,
                                  std::vector<SkinDiagnostic> &,
                                  const LuaConfiguredGameplayDocumentContinuation &loadAndDecode) {
           if (context.captureLegacyInputGeneration) {
             runtime.setLegacyInputGeneration(context.captureLegacyInputGeneration());
           }
           ResultSkinStateBridge bridge(context.initialData, 1, 0,
               &configuration, nullptr, nullptr,
               {.write = [&initialAudioVolumeWrites](int id, float value) {
                  initialAudioVolumeWrites.push_back({.selector = id, .value = value});
                  return true;
                }, .safetyPolicy = context.safetyPolicy});
           bridge.setArtworkProbe(artworkProbe);
           LuaFrameStateBinding frameState(&runtime, &bridge);
           return loadAndDecode();
         },
         .lr2BooleanProperty = [&decideState](int selector) {
           if (!decideState) return false;
           const auto property = decideState->booleanProperty({selector});
           return property.supported && property.value;
         },
         .safetyPolicy = context.safetyPolicy, .stop = context.stop,
         .externalActionsEnabled = context.externalActionsEnabled,
         .openBrowser = std::move(context.openBrowser)});
    result.diagnostics = std::move(loaded.diagnostics);
    if (loaded.cancelled || !loaded.document || hasErrors(result.diagnostics)) {
      return result;
    }
    auto document = std::move(*loaded.document);
    const int configuredType = document.model.model.header.type;
    const auto type = skinTargetTraitForType(configuredType);
    const bool matchesSurface = type && (context.initialData.decide
        ? type->kind == SkinTargetKind::Decide && context.expectedSkinType == 6
        : type->kind == SkinTargetKind::Result ||
              type->kind == SkinTargetKind::CourseResult);
    if (!matchesSurface ||
        (context.expectedSkinType != 0 &&
         configuredType != context.expectedSkinType)) {
      result.diagnostics.push_back(failure("skin.result_session.type_mismatch",
          "Configured document does not match the selected Beatoraja screen.",
          activation.entry.packageRelativePath));
      return result;
    }
    ResultSkinData resourceData = context.initialData;
    resourceData.skinName = document.model.model.header.name;
    resourceData.skinAuthor = document.model.model.header.author;
    auto runtimeStrings = resultRuntimeStrings(resourceData);
    std::array<std::optional<bool>, 3> artworkAvailable{};
    if (decideState) {
      // Any runtime callback, including a timer or event, can query arbitrary
      // options. Resolve them before rendering, even without an image destination.
      if (document.luaRuntime && !document.luaRuntime->callbackLiveness().empty()) {
        for (const int reference : {100, 101, 102}) (void)artworkProbe(reference);
      } else {
        for (const auto &binding : document.model.model.booleanProperties) {
          if (const auto *selector = std::get_if<SkinBuiltinPropertySelector>(&binding.source))
            (void)decideState->booleanProperty(*selector);
        }
      }
      for (const auto &[reference, pixels] : probed) {
        artworkAvailable[reference - 100] = pixels.has_value();
      }
    }
    auto planned = context.resourcePreparation.decodeAndPlan(
        {.revision = activation.revision.clone(), .entry = activation.entry,
         .fileSystem = *resourceFiles.fileSystem, .model = document.model,
         .configuration = document.configuration,
         .requiredRuntimeStrings = runtimeStrings,
         .builtinImagePaths = artworkPaths,
         .builtinImageReader = context.builtinImageReader,
         .builtinImageCache = context.builtinImageCache,
         .builtinImageCacheKey = context.builtinImageCacheKey,
         .probedBuiltinImages = std::move(probed),
         .safetyPolicy = context.safetyPolicy,
         .stop = context.stop});
    result.diagnostics.insert(result.diagnostics.end(),
                              std::make_move_iterator(planned.diagnostics.begin()),
                              std::make_move_iterator(planned.diagnostics.end()));
    if (planned.cancelled || !planned.plan || hasErrors(result.diagnostics)) {
      return result;
    }
    auto movieDevice = std::move(context.movieDevice);
#if ASOBMASHOW_ENABLE_SKIN_MOVIE_DEVICE
    if (!movieDevice) movieDevice = createSkinMovieDevice();
#endif
    auto preparedMovies = SkinMovieCatalog::prepare(
        {.fileSystem = *resourceFiles.fileSystem,
         .model = document.model,
         .configuration = document.configuration,
         .device = std::move(movieDevice),
         .safetyPolicy = context.safetyPolicy,
         .liveResourceCounters = context.liveResourceCounters,
         .stop = context.stop,
         .sessionDecodedBytes = planned.plan->decodedBytes -
             planned.plan->chartDecodedBytes});
    result.diagnostics.insert(
        result.diagnostics.end(),
        std::make_move_iterator(preparedMovies.diagnostics.begin()),
        std::make_move_iterator(preparedMovies.diagnostics.end()));
    if (preparedMovies.cancelled || !preparedMovies.catalog ||
        hasErrors(result.diagnostics)) {
      return result;
    }
    auto uploaded = SkinResourceCatalog::upload(std::move(*planned.plan),
                                                context.textureDevice,
                                                context.liveResourceCounters);
    result.diagnostics.insert(result.diagnostics.end(),
                              std::make_move_iterator(uploaded.diagnostics.begin()),
                              std::make_move_iterator(uploaded.diagnostics.end()));
    if (!uploaded.catalog || hasErrors(result.diagnostics)) return result;
    if (document.luaRuntime && !document.luaRuntime->enterRenderPhase().ok) {
      result.diagnostics.push_back(failure("skin_lua_render_phase_failed",
          "Result Lua skin could not enter its render phase."));
      return result;
    }
    uploaded.catalog->enterRenderPhase();
    result.session = std::unique_ptr<ResultSkinSession>(new ResultSkinSession(
        std::move(activation.revision), std::move(activation.entry),
        std::move(document.model), std::move(document.configuration),
        std::move(document.luaRuntime), std::move(uploaded.catalog),
        std::move(preparedMovies.catalog), std::move(context.profileId),
        std::move(context.storageRoots), context.resourcePreparation,
        std::move(context.textureDevice), std::move(context.builtinImageReader),
        std::move(context.liveResourceCounters),
        context.safetyPolicy, activation.reconciledSettings.viewport,
        std::move(runtimeStrings)));
    if (context.quadBackend) {
      result.session->quadRenderer_ =
          std::make_unique<rendering::SkinQuadBatchRenderer>(*context.quadBackend);
    }
    result.session->queuedAudioVolumeWrites_ = std::move(initialAudioVolumeWrites);
    if (decideState) {
      result.session->builtinImageCache_ = context.builtinImageCache;
      result.session->builtinImageCacheKey_ = std::move(context.builtinImageCacheKey);
      result.session->preparedDecideArtworkPaths_ = std::move(artworkPaths);
      result.session->decideArtworkAvailable_ = artworkAvailable;
    }
    result.session->captureLegacyInputGeneration_ =
        std::move(context.captureLegacyInputGeneration);
  } catch (...) {
    result.session.reset();
    result.diagnostics.push_back(failure("skin.result_session.create_failed",
        "Result skin session creation failed."));
  }
  return result;
}

bool ResultSkinSession::renderForExport(RenderContext &renderContext,
                                        const ResultSkinData &data,
                                        std::uint64_t frameSerial,
                                        std::int64_t elapsedMillis) {
  SuppressExternalActions externalActions(runtime_.get());
  struct RestoreActions {
    bool &suppressed;
    bool previous;
    Skin2DRenderer &renderer;
    SkinRetainedBlendState previousBlend;
    ~RestoreActions() {
      suppressed = previous;
      renderer.restoreRetainedBlendState(previousBlend);
    }
  } restore{suppressFrameActions_, std::exchange(suppressFrameActions_, true),
            renderer_, renderer_.captureRetainedBlendState()};
  return render(renderContext, data, frameSerial, elapsedMillis);
}

bool ResultSkinSession::renderForVideoExport(RenderContext &renderContext,
                                             const ResultSkinData &data,
                                             std::uint64_t frameSerial,
                                             std::int64_t elapsedMillis) {
  SuppressExternalActions externalActions(runtime_.get());
  struct RestoreActions {
    bool &suppressed;
    bool previous;
    ~RestoreActions() { suppressed = previous; }
  } restore{suppressExternalActions_, std::exchange(suppressExternalActions_, true)};
  if (!videoAudioInitialized_) {
    for (const auto &write : queuedAudioVolumeWrites_) {
      videoAudioVolumes_[static_cast<std::size_t>(write.selector - 17)] = write.value;
    }
    queuedAudioVolumeWrites_.clear();
    videoAudioInitialized_ = true;
  }
  return render(renderContext, data, frameSerial, elapsedMillis);
}

bool ResultSkinSession::render(RenderContext &renderContext,
                               const ResultSkinData &data,
                               std::uint64_t frameSerial,
                               std::int64_t elapsedMillis) {
  lastDiagnostics_.insert(lastDiagnostics_.end(),
                          std::make_move_iterator(pendingDiagnostics_.begin()),
                          std::make_move_iterator(pendingDiagnostics_.end()));
  pendingDiagnostics_.clear();
  if (!suppressFrameActions_) {
    currentEventMicros_ = std::max<std::int64_t>(0, elapsedMillis) * 1000;
  }
  if (!resources_ || !movies_ || frameSerial == 0) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.frame_invalid",
        "Result skin frame has no prepared resources or valid frame serial."));
    return false;
  }
  if (runtime_ && captureLegacyInputGeneration_) {
    try {
      runtime_->setLegacyInputGeneration(captureLegacyInputGeneration_());
    } catch (...) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.legacy_input_capture_failed",
          "Result skin input could not be captured for the frame."));
      return false;
    }
  }
  ResultSkinData skinData = data;
  skinData.skinName = model_.model.header.name;
  skinData.skinAuthor = model_.model.header.author;
  const auto artworkAvailable = [this](int reference) {
    return decideArtworkAvailable_[reference - 100].value_or(false) ||
           resources_->builtinImageResource(reference);
  };
  skinData.stageFileAvailable = artworkAvailable(100);
  skinData.backBmpAvailable = artworkAvailable(101);
  skinData.bannerAvailable = artworkAvailable(102);
  // Photo evaluation may initialize active timers, but must not advance the
  // live session's timer-gated events. Video export owns a separate session.
  std::unordered_map<int, std::int64_t> exportTimerValues;
  if (suppressFrameActions_) exportTimerValues = customTimerValues_;
  auto &timerValues = suppressFrameActions_ ? exportTimerValues : customTimerValues_;
  std::vector<ResultSkinAudioVolumeWrite> frameAudioVolumeWrites;
  std::optional<float> frameRankingPosition;
  auto audioVolumes = suppressExternalActions_
                          ? videoAudioVolumes_
                          : std::array<std::optional<float>, 3>{};
  for (const auto &write : queuedAudioVolumeWrites_) {
    audioVolumes[static_cast<std::size_t>(write.selector - 17)] = write.value;
  }
  ResultSkinStateBridge bridge(std::move(skinData), frameSerial, elapsedMillis,
      &configuration_, &model_.model, &timerValues,
      {.volumes = audioVolumes,
       .write = [this, &frameAudioVolumeWrites, &frameRankingPosition](int id, float value) {
         if (suppressFrameActions_) return true;
         if (id == 8) {
           if (!suppressExternalActions_) frameRankingPosition = value;
           return true;
         }
         if (safetyPolicy_.enforces(SkinSafetyGuard::LuaResourceBudget) &&
             queuedAudioVolumeWrites_.size() + frameAudioVolumeWrites.size() >= 64) {
           return false;
         }
         frameAudioVolumeWrites.push_back({.selector = id, .value = value});
         return true;
       }, .safetyPolicy = safetyPolicy_});
  LuaFrameStateBinding frameState(
      runtime_.get(), &bridge,
      {.context = this, .execute = &ResultSkinSession::executeHostEvent});
  const auto &header = model_.model.header;
  const auto viewport = evaluatePlaySkinViewport(
      {.width = static_cast<double>(header.width),
       .height = static_cast<double>(header.height)},
      {.x = 0.0, .y = 0.0, .width = static_cast<double>(rendering::window_width),
       .height = static_cast<double>(rendering::window_height)}, viewportSettings_);
  if (!viewport.valid) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.viewport_invalid",
        "Result skin viewport could not be evaluated from its selected settings."));
    return false;
  }
  if (runtime_ != nullptr) {
    const auto begun = runtime_->beginFrame(frameSerial);
    if (!begun.ok) {
      lastDiagnostics_.push_back(begun.failure.value_or(failure(
          "skin.result_session.frame_begin_failed",
          "Result Lua runtime rejected the render frame.")));
      return false;
    }
  }
  auto queuedWriters = suppressFrameActions_
                           ? std::vector<QueuedWriterInvocation>{}
                           : std::exchange(queuedWriterInvocations_, {});
  for (const auto &invocation : queuedWriters) {
    if (runtime_ == nullptr) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.writer_runtime_missing",
          "Result skin writer callback requires a Lua runtime."));
      queuedWriterInvocations_.clear();
      return false;
    }
    const auto binding = std::ranges::find_if(
        model_.model.floatWriters, [&](const SkinFloatWriterBinding &candidate) {
          return candidate.id == invocation.writer;
        });
    if (binding == model_.model.floatWriters.end() ||
        !std::holds_alternative<LuaCallbackId>(binding->source)) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.writer_binding_missing",
          "Result skin writer binding is absent."));
      queuedWriterInvocations_.clear();
      return false;
    }
    const std::array<LuaScalar, 1> arguments{
        LuaScalar{invocation.normalizedValue}};
    const auto callback = runtime_->invoke(
        std::get<LuaCallbackId>(binding->source), arguments);
    if (callback.failure) {
      lastDiagnostics_.push_back(std::move(*callback.failure));
      queuedWriterInvocations_.clear();
      return false;
    }
  }
  for (std::size_t timerIndex = 0;
       timerIndex < model_.model.customTimers.size(); ++timerIndex) {
    const auto &timer = model_.model.customTimers[timerIndex];
    const auto lastDefinition =
        customTimerLastDefinitionIndexes_.find(timer.id);
    if (lastDefinition == customTimerLastDefinitionIndexes_.end() ||
        lastDefinition->second != timerIndex) {
      continue;
    }
    std::int64_t value = bridge.timerProperty({.value = timer.id});
    if (timer.timer) {
      const auto binding = std::ranges::find_if(
          model_.model.timerProperties, [&](const SkinTimerPropertyBinding &candidate) {
            return candidate.id == *timer.timer;
          });
      if (binding == model_.model.timerProperties.end()) {
        lastDiagnostics_.push_back(failure("skin.result_session.custom_timer_missing",
            "Result custom timer binding is absent."));
        return false;
      }
      if (const auto *builtin = std::get_if<SkinBuiltinPropertySelector>(
              &binding->source)) {
        value = bridge.timerProperty(*builtin);
      } else if (runtime_ != nullptr) {
        const auto callback = runtime_->invoke(
            std::get<LuaCallbackId>(binding->source), {});
        if (callback.failure || !callback.value ||
            (safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit) &&
             !std::holds_alternative<std::int64_t>(*callback.value))) {
          if (!safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit)) {
            bridge.setCustomTimer(timer.id, std::numeric_limits<std::int64_t>::min());
            continue;
          }
          lastDiagnostics_.push_back(callback.failure.value_or(failure(
              "skin.result_session.custom_timer_type",
              "Result custom timer did not return an integer timestamp.")));
          return false;
        }
        value = !safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit)
                    ? luaJToLong(*callback.value)
                    : std::get<std::int64_t>(*callback.value);
      } else {
        lastDiagnostics_.push_back(failure(
            "skin.result_session.custom_timer_runtime_missing",
            "Result custom timer callback requires a Lua runtime."));
        return false;
      }
    }
    bridge.setCustomTimer(timer.id, value);
  }
  for (std::size_t eventIndex = 0;
       !suppressFrameActions_ && eventIndex < model_.model.customEvents.size();
       ++eventIndex) {
    const auto &event = model_.model.customEvents[eventIndex];
    const auto lastDefinition =
        customEventLastDefinitionIndexes_.find(event.id);
    if (lastDefinition == customEventLastDefinitionIndexes_.end() ||
        lastDefinition->second != eventIndex) {
      continue;
    }
    if (!event.condition) continue;
    bool active = false;
    {
      const auto condition = std::ranges::find_if(
          model_.model.booleanProperties,
          [&](const SkinBooleanPropertyBinding &candidate) {
            return candidate.id == *event.condition;
          });
      if (condition == model_.model.booleanProperties.end()) {
        lastDiagnostics_.push_back(failure(
            "skin.result_session.custom_event_condition_missing",
            "Result custom event condition is absent."));
        return false;
      }
      if (const auto *builtin = std::get_if<SkinBuiltinPropertySelector>(
              &condition->source)) {
        active = bridge.booleanProperty(*builtin).value;
      } else {
        if (runtime_ == nullptr) {
          lastDiagnostics_.push_back(failure(
              "skin.result_session.custom_event_runtime_missing",
              "Result custom event callback requires a Lua runtime."));
          return false;
        }
        const auto callback = runtime_->invoke(
            std::get<LuaCallbackId>(condition->source), {});
        if (callback.failure || !callback.value ||
            (safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit) &&
             !std::holds_alternative<bool>(*callback.value))) {
          if (!safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit)) continue;
          lastDiagnostics_.push_back(callback.failure.value_or(failure(
              "skin.result_session.custom_event_condition_type",
              "Result custom event condition did not return a boolean.")));
          return false;
        }
        active = !safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit)
                     ? luaJToBoolean(*callback.value)
                     : std::get<bool>(*callback.value);
      }
    }
    if (!active) continue;
    const std::int64_t now = elapsedMillis * 1000;
    const auto previous = customEventLastExecutionMicros_.find(event.id);
    if (previous != customEventLastExecutionMicros_.end() &&
        now - previous->second <
            static_cast<std::int64_t>(event.minimumIntervalMillis) * 1000) {
      continue;
    }
    if (!queueEventBinding(event.action, {}, now)) {
      return false;
    }
    customEventLastExecutionMicros_.insert_or_assign(event.id, now);
  }
  auto queuedInvocations = suppressFrameActions_
                               ? std::vector<QueuedEventInvocation>{}
                               : std::exchange(queuedEventInvocations_, {});
  for (const auto &invocation : queuedInvocations) {
    if (runtime_ == nullptr) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.custom_event_runtime_missing",
          "Result custom event callback requires a Lua runtime."));
      queuedEventInvocations_.clear();
      return false;
    }
    const auto binding = std::ranges::find_if(
        model_.model.events, [&](const SkinEventBinding &candidate) {
          return candidate.id == invocation.eventBinding;
        });
    if (binding == model_.model.events.end() ||
        !std::holds_alternative<LuaCallbackId>(binding->source)) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.custom_event_binding_missing",
          "Result custom event action binding is absent."));
      queuedEventInvocations_.clear();
      return false;
    }
    std::array<LuaScalar, 2> arguments{};
    for (std::size_t index = 0; index < invocation.argumentCount; ++index) {
      arguments[index] = static_cast<std::int64_t>(invocation.arguments[index]);
    }
    const auto callback = runtime_->invoke(
        std::get<LuaCallbackId>(binding->source),
        std::span<const LuaScalar>{arguments.data(), invocation.argumentCount});
    if (callback.failure) {
      if (!safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit)) continue;
      lastDiagnostics_.push_back(std::move(*callback.failure));
      queuedEventInvocations_.clear();
      return false;
    }
  }
  SkinExternalFrameOwnership ownership(frameSerial, 1);
  auto evaluated = renderer_.evaluateFrame(
      {.frameSerial = frameSerial, .sessionSerial = 1,
       .visualTimeMicros = elapsedMillis * 1000, .model = model_,
       .configuration = configuration_, .resources = *resources_, .movies = movies_.get(),
       .viewport = viewport,
       .runtime = runtime_.get(), .state = bridge, .safetyPolicy = safetyPolicy_,
       .gaugeRandomSource = gaugeRandom_.get(),
       .pointerUiPosition = pointerUiPosition_},
      std::move(ownership));
  if (!evaluated.submitReady) {
    lastDiagnostics_.insert(lastDiagnostics_.end(),
                            std::make_move_iterator(evaluated.diagnostics.begin()),
                            std::make_move_iterator(evaluated.diagnostics.end()));
    if (!hasErrors(lastDiagnostics_)) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.frame_evaluation_failed",
          "Result skin frame evaluation did not produce a drawable command buffer."));
    }
    return false;
  }
  if (!renderer_.submit(*evaluated.submitReady, *resources_, renderContext,
                        *quadRenderer_, movies_.get(), viewport)) {
    lastDiagnostics_.insert(lastDiagnostics_.end(),
                            std::make_move_iterator(evaluated.diagnostics.begin()),
                            std::make_move_iterator(evaluated.diagnostics.end()));
    lastDiagnostics_.push_back(failure(
        "skin.result_session.frame_submission_failed",
        "Result skin frame submission could not be prepared."));
    return false;
  }
  lastDiagnostics_.insert(lastDiagnostics_.end(),
                          std::make_move_iterator(evaluated.diagnostics.begin()),
                          std::make_move_iterator(evaluated.diagnostics.end()));
  if (!suppressFrameActions_) {
    publishedInteractionLayout_ = std::move(evaluated.interactionLayout);
    if (frameRankingPosition) queuedRankingPosition_ = frameRankingPosition;
    if (suppressExternalActions_) {
      for (const auto &write : frameAudioVolumeWrites) {
        videoAudioVolumes_[static_cast<std::size_t>(write.selector - 17)] = write.value;
      }
    } else {
      queuedAudioVolumeWrites_.insert(queuedAudioVolumeWrites_.end(),
          frameAudioVolumeWrites.begin(), frameAudioVolumeWrites.end());
    }
  }
  return true;
}

std::vector<SkinDiagnostic> ResultSkinSession::takeLastDiagnostics() {
  return std::exchange(lastDiagnostics_, {});
}

std::vector<int> ResultSkinSession::takeQueuedBuiltinEventIds() {
  return std::exchange(queuedBuiltinEventIds_, {});
}

std::vector<ResultSkinAudioVolumeWrite>
ResultSkinSession::takeQueuedAudioVolumeWrites() {
  return std::exchange(queuedAudioVolumeWrites_, {});
}

std::optional<float> ResultSkinSession::takeQueuedRankingPosition() {
  return std::exchange(queuedRankingPosition_, std::nullopt);
}

bool ResultSkinSession::queueEvent(int eventId, std::span<const int> arguments,
                                   long long eventMicros,
                                   std::span<const int> resolutionPath) {
  if (arguments.size() > 2) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.event_argument_count",
        "Result skin events accept no more than two arguments."));
    return false;
  }
  if (const auto customIndex = customEventLastDefinitionIndexes_.find(eventId);
      customIndex != customEventLastDefinitionIndexes_.end()) {
    const auto &custom = model_.model.customEvents[customIndex->second];
    if (std::ranges::find(resolutionPath, eventId) != resolutionPath.end()) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.custom_event_cycle",
          "Result skin custom event action references itself recursively."));
      return false;
    }
    std::vector<int> nestedResolutionPath(resolutionPath.begin(),
                                          resolutionPath.end());
    nestedResolutionPath.push_back(eventId);
    if (!queueEventBinding(custom.action, arguments, eventMicros,
                           nestedResolutionPath)) {
      return false;
    }
    customEventLastExecutionMicros_.insert_or_assign(custom.id, eventMicros);
    return true;
  }

  // Video sessions still resolve and execute custom Lua events above. Only
  // built-in host actions are inert, including those reached through aliases.
  if (suppressExternalActions_) return true;

  // open_ir is the only EventFactory action with an AsoBMaShow result
  // transition. Replay-save and selector-only events have no equivalent here;
  // preserve Beatoraja's successful no-op behavior and emit one contextual
  // warning instead of rejecting the skin.
  if (eventId != 210 || model_.model.header.type == 6) {
    reportUnsupportedEvent(eventId);
    return true;
  }
  if (queuedEventInvocations_.size() + queuedBuiltinEventIds_.size() +
          queuedWriterInvocations_.size() + queuedAudioVolumeWrites_.size() >=
      64) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.event_queue_full",
        "Result skin event queue reached its frame limit."));
    return false;
  }
  queuedBuiltinEventIds_.push_back(eventId);
  return true;
}

bool ResultSkinSession::queueEventBinding(SkinEventBindingId id,
                                          std::span<const int> arguments,
                                          long long eventMicros,
                                          std::span<const int> resolutionPath) {
  const auto binding = std::ranges::find_if(
      model_.model.events, [id](const SkinEventBinding &candidate) {
        return candidate.id == id;
      });
  if (binding == model_.model.events.end()) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.custom_event_binding_missing",
        "Result custom event action binding is absent."));
    return false;
  }
  if (const auto *builtin =
          std::get_if<SkinBuiltinPropertySelector>(&binding->source)) {
    const auto *eventId = std::get_if<int>(&builtin->value);
    if (eventId == nullptr) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.custom_event_binding_invalid",
          "Result custom event action is not a numeric event ID."));
      return false;
    }
    return queueEvent(*eventId, arguments, eventMicros, resolutionPath);
  }
  if (runtime_ == nullptr) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.custom_event_runtime_missing",
        "Result custom event callback requires a Lua runtime."));
    return false;
  }
  if (queuedEventInvocations_.size() + queuedBuiltinEventIds_.size() +
          queuedWriterInvocations_.size() + queuedAudioVolumeWrites_.size() >=
      64) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.event_queue_full",
        "Result skin event queue reached its frame limit."));
    return false;
  }
  QueuedEventInvocation invocation{.eventBinding = binding->id,
                                    .argumentCount = arguments.size(),
                                    .eventMicros = eventMicros};
  std::ranges::copy(arguments, invocation.arguments.begin());
  queuedEventInvocations_.push_back(std::move(invocation));
  return true;
}

bool ResultSkinSession::queueWriterInvocation(
    const SkinWriterInvocation &invocation) {
  if (!std::isfinite(invocation.normalizedValue)) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.writer_value_nonfinite",
        "Result skin writer input must be finite."));
    return false;
  }
  const auto binding = std::ranges::find_if(
      model_.model.floatWriters, [&](const SkinFloatWriterBinding &candidate) {
        return candidate.id == invocation.writer;
      });
  if (binding == model_.model.floatWriters.end()) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.writer_missing",
        "Result skin writer ID is not present in the validated model."));
    return false;
  }
  if (const auto *builtin =
          std::get_if<SkinBuiltinPropertySelector>(&binding->source)) {
    const auto selector = resultFloatWriterSelector(*builtin);
    if (!selector) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.writer_builtin_unsupported",
          "Result skin built-in writer has no result-context equivalent."));
      return false;
    }
    if (*selector == 8) {
      if (!std::isfinite(invocation.normalizedValue)) return false;
      if (invocation.normalizedValue < 0.0F ||
          invocation.normalizedValue >= 1.0F) return true;
      if (!suppressExternalActions_) {
        queuedRankingPosition_ = invocation.normalizedValue;
      }
      return true;
    }
    if (*selector == 20) {
      // FloatPropertyFactory only mutates practice-position on BMSPlayer.
      // AbstractResult accepts this writer as an inert successful operation.
      return true;
    }
    if (*selector < 17 || *selector > 19 ||
        queuedEventInvocations_.size() + queuedBuiltinEventIds_.size() +
                queuedWriterInvocations_.size() +
                queuedAudioVolumeWrites_.size() >=
            64) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.writer_queue_full",
          "Result skin writer queue reached its frame limit."));
      return false;
    }
    if (suppressExternalActions_) return true;
    queuedAudioVolumeWrites_.push_back(
        {.selector = *selector,
         .value = static_cast<float>(std::clamp(
             invocation.normalizedValue, 0.0F, 1.0F))});
    return true;
  }
  if (runtime_ == nullptr) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.writer_runtime_missing",
        "Result skin writer callback requires a Lua runtime."));
    return false;
  }
  if (queuedEventInvocations_.size() + queuedBuiltinEventIds_.size() +
          queuedWriterInvocations_.size() + queuedAudioVolumeWrites_.size() >=
      64) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.writer_queue_full",
        "Result skin writer queue reached its frame limit."));
    return false;
  }
  queuedWriterInvocations_.push_back(
      {.writer = invocation.writer,
       .normalizedValue = std::clamp(invocation.normalizedValue, 0.0F, 1.0F)});
  return true;
}

void ResultSkinSession::reportUnsupportedEvent(int eventId) {
  if (!reportedUnsupportedEventIds_.insert(eventId).second) return;
  pendingDiagnostics_.push_back(
      {.code = "skin.result_session.event_unavailable",
       .message = "Result skin event " + std::to_string(eventId) +
                  " has no equivalent in this result context.",
       .severity = DiagnosticSeverity::Warning});
}

LuaSkinEventExecutionResult ResultSkinSession::executeHostEvent(
    void *opaque, int eventId, std::span<const int> arguments) noexcept {
  if (opaque == nullptr) {
    return {.failure = SkinDiagnostic{
                .code = "skin_lua_event_executor_unavailable",
                .message = "Skin event executor has no active result session."}};
  }
  auto &session = *static_cast<ResultSkinSession *>(opaque);
  if (session.suppressFrameActions_) return {};
  try {
    if (session.queueEvent(eventId, arguments, session.currentEventMicros_)) {
      return {};
    }
    return {.failure = SkinDiagnostic{
                .code = "skin_lua_event_execution_failed",
                .message = "Result skin event could not be queued."}};
  } catch (...) {
    return {.failure = SkinDiagnostic{
                .code = "skin_lua_event_execution_failed",
                .message = "Result skin event could not be queued."}};
  }
}

bool ResultSkinSession::requiresRuntimeStringRefresh(
    const ResultSkinData &data) const {
  const auto runtimeStrings = resultRuntimeStrings(data);
  return std::ranges::any_of(runtimeStrings, [this](const std::string &value) {
    return std::ranges::find(preparedRuntimeStrings_, value) ==
           preparedRuntimeStrings_.end();
  });
}

bool ResultSkinSession::refreshDecideResources(const ResultSkinData &data) {
  if (resultBuiltinImagePaths(data) != preparedDecideArtworkPaths_) {
    return rebuildResources(data);
  }
  return refreshRuntimeStrings(data);
}

bool ResultSkinSession::refreshRuntimeStrings(const ResultSkinData &data) {
  if (requiresRuntimeStringRefresh(data)) return rebuildResources(data);
  lastDiagnostics_.clear();
  return true;
}

bool ResultSkinSession::rebuildResources(const ResultSkinData &data) {
  lastDiagnostics_.clear();
  if (resourcePreparation_ == nullptr || !textureDevice_ ||
      !liveResourceCounters_) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.refresh_context_invalid",
        "Result skin resources cannot refresh without their session services."));
    return false;
  }
  try {
    auto resourceFiles = LuaSkinFileSystem::create(
        {.revision = revision_.readView(), .entry = entry_,
         .storageRoots = storageRoots_, .profileId = profileId_,
         .safetyPolicy = safetyPolicy_});
    if (!resourceFiles.fileSystem) {
      lastDiagnostics_.push_back(failure(
          "skin.result_session.refresh_filesystem_create_failed",
          resourceFiles.failure ? resourceFiles.failure->message
                                : "Result skin refresh filesystem could not be created."));
      return false;
    }
    ResultSkinData resourceData = data;
    resourceData.skinName = model_.model.header.name;
    resourceData.skinAuthor = model_.model.header.author;
    auto runtimeStrings = resultRuntimeStrings(resourceData);
    auto paths = resultBuiltinImagePaths(data);
    SkinResourcePreparationInputs inputs{
        .revision = revision_.clone(), .entry = entry_,
        .fileSystem = *resourceFiles.fileSystem, .model = model_,
        .configuration = configuration_, .requiredRuntimeStrings = runtimeStrings,
        .builtinImagePaths = paths, .builtinImageReader = builtinImageReader_,
        .builtinImageCache = builtinImageCache_, .builtinImageCacheKey = builtinImageCacheKey_,
        .safetyPolicy = safetyPolicy_};
    // Recheck options that queried an image even if it had no path at
    // configuration time. Publish their values only after a successful upload.
    auto available = decideArtworkAvailable_;
    for (const int reference : {100, 101, 102}) {
      auto &flag = available[reference - 100];
      if (!flag.has_value()) continue;
      auto &pixels = inputs.probedBuiltinImages[reference];
      if (const auto path = paths.find(reference); path != paths.end()) {
        pixels = probeDecideArtwork(inputs, path->second);
      }
      flag = pixels.has_value();
    }
    auto planned = resourcePreparation_->decodeAndPlan(std::move(inputs));
    lastDiagnostics_.insert(lastDiagnostics_.end(),
                            std::make_move_iterator(planned.diagnostics.begin()),
                            std::make_move_iterator(planned.diagnostics.end()));
    if (planned.cancelled || !planned.plan || hasErrors(lastDiagnostics_)) {
      return false;
    }
    auto uploaded = SkinResourceCatalog::upload(
        std::move(*planned.plan), textureDevice_, liveResourceCounters_);
    lastDiagnostics_.insert(lastDiagnostics_.end(),
                            std::make_move_iterator(uploaded.diagnostics.begin()),
                            std::make_move_iterator(uploaded.diagnostics.end()));
    if (!uploaded.catalog || hasErrors(lastDiagnostics_)) return false;
    uploaded.catalog->enterRenderPhase();
    resources_ = std::move(uploaded.catalog);
    preparedRuntimeStrings_ = std::move(runtimeStrings);
    if (data.decide) {
      preparedDecideArtworkPaths_ = std::move(paths);
      decideArtworkAvailable_ = available;
    }
    return true;
  } catch (...) {
    lastDiagnostics_.push_back(failure(
        "skin.result_session.refresh_failed",
        "Result skin resources could not be refreshed."));
    return false;
  }
}

bool ResultSkinSession::queuePointerDown(UiLogicalPoint point,
                                         long long eventMicros,
                                         PresentationUiHit *capturedHit) {
  setPointerPosition(point);
  if (!resultSkinInputAvailable(model_.model.timing.inputMillis, eventMicros) ||
      !publishedInteractionLayout_ ||
      queuedEventInvocations_.size() + queuedBuiltinEventIds_.size() +
              queuedWriterInvocations_.size() +
              queuedAudioVolumeWrites_.size() >=
          64) {
    return false;
  }
  const PresentationUiHit hit = publishedInteractionLayout_->hitTestUiControl(point);
  if (hit.kind == PresentationUiControlKind::Image) {
    const auto invocation = publishedInteractionLayout_->eventInvocationFor(
        hit, point, eventMicros);
    if (!invocation) return false;
    const auto binding = std::ranges::find_if(
        model_.model.events, [&](const SkinEventBinding &candidate) {
          return candidate.id.value == invocation->eventBinding;
        });
    if (binding == model_.model.events.end()) {
      return false;
    }
    return queueEventBinding(binding->id, {&invocation->argument, 1},
                             invocation->eventMicros);
  }
  const auto invocation = publishedInteractionLayout_->writerInvocationFor(
      hit, point, eventMicros);
  if (!invocation || !queueWriterInvocation(*invocation)) {
    return false;
  }
  if (capturedHit != nullptr) {
    *capturedHit = hit;
  }
  return true;
}

bool ResultSkinSession::queuePointerMove(const PresentationUiHit &capturedHit,
                                         UiLogicalPoint point,
                                         long long eventMicros) {
  setPointerPosition(point);
  if (!publishedInteractionLayout_) {
    return false;
  }
  const auto invocation = publishedInteractionLayout_->writerInvocationFor(
      capturedHit, point, eventMicros);
  return invocation && queueWriterInvocation(*invocation);
}

int ResultSkinSession::inputMillis() const noexcept {
  return model_.model.timing.inputMillis;
}

int ResultSkinSession::sceneMillis() const noexcept {
  return model_.model.timing.sceneMillis;
}

int ResultSkinSession::fadeoutMillis() const noexcept {
  return model_.model.timing.fadeoutMillis;
}

const SkinEntryId &ResultSkinSession::entry() const noexcept { return entry_; }

} // namespace skin
