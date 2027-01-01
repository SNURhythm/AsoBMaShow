#include "skin/beatoraja/Skin2DRenderer.h"
#include "skin/beatoraja/SkinTextVariation.h"
#include "music_select_runtime_ledger_assertions.h"
#include "skin/beatoraja/SkinBpmGraphRenderer.h"
#include "skin/beatoraja/SkinGaugeGraphRenderer.h"
#include "skin/beatoraja/SkinHitErrorVisualizerRenderer.h"
#include "skin/beatoraja/SkinNoteDistributionGraphRenderer.h"
#include "skin/beatoraja/SkinTimingVisualizerRenderer.h"

#include "FileChecksum.h"
#include "skin/SkinStoragePaths.h"
#include "skin/beatoraja/LuaSkinFileSystem.h"
#include "skin/beatoraja/LuaJValueCoercion.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace {

namespace fs = std::filesystem;
using namespace skin;

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void writeText(const fs::path &path, std::string_view value) {
  fs::create_directories(path.parent_path());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(value.data(), static_cast<std::streamsize>(value.size()));
}

class TempDirectory final {
public:
  TempDirectory() {
    static std::atomic_uint64_t serial{0};
    do {
      root_ = fs::temp_directory_path() /
              ("asobmashow-skin-command-" + std::to_string(++serial));
    } while (!fs::create_directory(root_));
  }

  ~TempDirectory() {
    std::error_code ignored;
    fs::remove_all(root_, ignored);
  }

  const fs::path &root() const noexcept { return root_; }

private:
  fs::path root_;
};

class AcceptFiles final : public SkinAliasDetector {
public:
  SkinRejectedLinkKind inspectNoFollow(const fs::path &) const override {
    return SkinRejectedLinkKind::None;
  }
};

class RuntimeHarness final {
public:
  explicit RuntimeHarness(std::string_view expression = "nil")
      : roots_{.visiblePackages = temp_.root() / "visible",
               .privateRevisions = temp_.root() / "revisions",
               .privateCatalog = temp_.root() / "catalog",
               .profileOverlays = temp_.root() / "overlays"},
        package_(*normalizePackageId("CommandContract").package),
        entry_(*normalizeEntryPath(package_, "skin/main.luaskin").entry) {
    const fs::path source = temp_.root() / "source";
    writeText(source / "skin/main.luaskin",
              "local fail=function() error('forced failure') end\n"
              "local number=function() return 42 end\n"
              "local fractional_number=function() return 4.9 end\n"
              "local hidden=function() return false end\n"
              "local forbidden_timer=function() error('timer invoked') end\n"
              "local callback_order=0\n"
              "local ordered_timer=function() callback_order=callback_order+1 "
              "return 0 end\n"
              "local ordered_rate=function() if callback_order~=2 then "
              "error('rate before timer') end return 0.5 end\n"
              "local text_observed=false\n"
              "local text_hidden=function() text_observed=false return false end\n"
              "local text_value=function() text_observed=true return 'A' end\n"
              "local text_seen=function() return text_observed end\n"
              "return {type=0,w=1280,h=720,name='command-test',"
              "host_fail_callback=fail,host_number_callback=number,"
              "host_fractional_number_callback=fractional_number,"
              "host_false_callback=hidden,"
              "host_forbidden_timer_callback=forbidden_timer,"
              "host_ordered_timer_callback=ordered_timer,"
              "host_ordered_rate_callback=ordered_rate,"
              "host_text_hidden_callback=text_hidden,"
              "host_text_value_callback=text_value,"
              "host_text_seen_callback=text_seen,"
              "host_parity_callback=function() return " +
                  std::string(expression) + " end}");
    SkinTreeSnapshotter snapshotter(roots_, aliases_);
    auto snapshot = snapshotter.snapshot(source, package_, {}, {});
    expect(snapshot.prepared.has_value(), "runtime fixture snapshots");
    if (!snapshot.prepared) {
      return;
    }
    prepared_.emplace(std::move(*snapshot.prepared));
    auto fileSystem = LuaSkinFileSystem::create(
        {.revision = prepared_->readView(),
         .entry = entry_,
         .storageRoots = roots_,
         .profileId =
             *makeSkinProfileId("33333333-3333-4333-8333-333333333333")});
    expect(fileSystem.fileSystem != nullptr, "runtime filesystem creates");
    auto created = LuaSkinRuntime::create(
        {.purpose = LuaRuntimePurpose::Gameplay,
         .fileSystem = std::move(fileSystem.fileSystem)});
    runtime_ = std::move(created.runtime);
    expect(runtime_ != nullptr, "gameplay runtime creates");
    if (!runtime_) {
      return;
    }
    auto header = runtime_->loadHeader();
    expect(header.value.has_value(), "runtime header executes");
    if (header.value) {
      parityCallback_ = header.value->callbackNamed("host_parity_callback");
      failCallback_ = header.value->callbackNamed("host_fail_callback");
      expect(failCallback_.has_value(), "runtime failure callback is retained");
      numberCallback_ = header.value->callbackNamed("host_number_callback");
      fractionalNumberCallback_ =
          header.value->callbackNamed("host_fractional_number_callback");
      falseCallback_ = header.value->callbackNamed("host_false_callback");
      forbiddenTimerCallback_ =
          header.value->callbackNamed("host_forbidden_timer_callback");
      orderedTimerCallback_ =
          header.value->callbackNamed("host_ordered_timer_callback");
      orderedRateCallback_ =
          header.value->callbackNamed("host_ordered_rate_callback");
      textHiddenCallback_ = header.value->callbackNamed("host_text_hidden_callback");
      textValueCallback_ = header.value->callbackNamed("host_text_value_callback");
      textSeenCallback_ = header.value->callbackNamed("host_text_seen_callback");
      expect(numberCallback_ && fractionalNumberCallback_ && falseCallback_ &&
                 forbiddenTimerCallback_ && orderedTimerCallback_ &&
                 orderedRateCallback_,
             "runtime ordering callbacks are retained");
    }
    header.value.reset();
    auto configured = runtime_->loadConfigured({});
    expect(configured.value.has_value(), "runtime configured phase executes");
    configured.value.reset();
    expect(runtime_->enterRenderPhase().ok, "runtime enters render phase");
  }

  LuaSkinRuntime &runtime() { return *runtime_; }
  LuaCallbackId parityCallback() const { return *parityCallback_; }
  LuaCallbackId failCallback() const { return *failCallback_; }
  LuaCallbackId numberCallback() const { return *numberCallback_; }
  LuaCallbackId fractionalNumberCallback() const {
    return *fractionalNumberCallback_;
  }
  LuaCallbackId falseCallback() const { return *falseCallback_; }
  LuaCallbackId forbiddenTimerCallback() const {
    return *forbiddenTimerCallback_;
  }
  LuaCallbackId orderedTimerCallback() const { return *orderedTimerCallback_; }
  LuaCallbackId orderedRateCallback() const { return *orderedRateCallback_; }
  LuaCallbackId textHiddenCallback() const { return *textHiddenCallback_; }
  LuaCallbackId textValueCallback() const { return *textValueCallback_; }
  LuaCallbackId textSeenCallback() const { return *textSeenCallback_; }

private:
  TempDirectory temp_;
  SkinStorageRoots roots_;
  SkinPackageId package_;
  SkinEntryId entry_;
  AcceptFiles aliases_;
  std::optional<PreparedSkinRevision> prepared_;
  std::unique_ptr<LuaSkinRuntime> runtime_;
  std::optional<LuaCallbackId> parityCallback_;
  std::optional<LuaCallbackId> failCallback_;
  std::optional<LuaCallbackId> numberCallback_;
  std::optional<LuaCallbackId> fractionalNumberCallback_;
  std::optional<LuaCallbackId> falseCallback_;
  std::optional<LuaCallbackId> forbiddenTimerCallback_;
  std::optional<LuaCallbackId> orderedTimerCallback_;
  std::optional<LuaCallbackId> orderedRateCallback_;
  std::optional<LuaCallbackId> textHiddenCallback_;
  std::optional<LuaCallbackId> textValueCallback_;
  std::optional<LuaCallbackId> textSeenCallback_;
};

class FakeResources final : public SkinPreparedResourceView {
public:
  void addImage(SkinResourceId id, SkinSourceRect authored, int width = 100,
                int height = 100) {
    PreparedSkinResource resource;
    resource.id = id;
    resource.width = width;
    resource.height = height;
    resource.regions = {authored};
    resource.regionMappings = {{.authored = authored, .resolved = authored}};
    images_.emplace(id, std::move(resource));
  }

  void addImageAtlas(SkinResourceId id,
                     const std::vector<SkinSourceRect> &regions, int width,
                     int height) {
    PreparedSkinResource resource;
    resource.id = id;
    resource.width = width;
    resource.height = height;
    resource.regions = regions;
    resource.regionMappings.reserve(regions.size());
    for (const auto &region : regions) {
      resource.regionMappings.push_back(
          {.authored = region, .resolved = region});
    }
    images_.emplace(id, std::move(resource));
  }

  void addBuiltinImage(int reference, SkinResourceId resource,
                       SkinSourceRect authored, int width = 100,
                       int height = 100) {
    addImage(resource, authored, width, height);
    builtinImages_.insert_or_assign(reference, resource);
  }

  std::optional<SkinResourceId>
  builtinImageResource(int reference) const noexcept override {
    const auto found = builtinImages_.find(reference);
    return found == builtinImages_.end()
               ? std::nullopt
               : std::optional<SkinResourceId>(found->second);
  }

  const PreparedSkinResource *find(SkinResourceId id) const noexcept override {
    const auto found = images_.find(id);
    return found == images_.end() ? nullptr : &found->second;
  }

  const SkinResolvedRegion *
  findResolvedRegion(SkinResourceId id,
                     const SkinSourceRect &authored) const noexcept override {
    const auto *resource = find(id);
    if (!resource) {
      return nullptr;
    }
    const auto found = std::ranges::find_if(
        resource->regionMappings, [&](const SkinResolvedRegion &mapping) {
          return mapping.authored.x == authored.x &&
                 mapping.authored.y == authored.y &&
                 mapping.authored.w == authored.w &&
                 mapping.authored.h == authored.h &&
                 mapping.authored.gridColumn == authored.gridColumn &&
                 mapping.authored.gridRow == authored.gridRow &&
                 mapping.authored.gridColumns == authored.gridColumns &&
                 mapping.authored.gridRows == authored.gridRows;
        });
    return found == resource->regionMappings.end() ? nullptr : &*found;
  }

  const PreparedSkinTextAtlas *
  findTextAtlas(SkinTextAtlasId id) const noexcept override {
    const auto found = atlases_.find(id);
    return found == atlases_.end() ? nullptr : &found->second;
  }

  const PreparedSkinTextAtlas *
  findTextAtlasForObject(SkinObjectId object) const noexcept override {
    const auto found = textAtlasesByObject_.find(object);
    return found == textAtlasesByObject_.end() ? nullptr
                                               : findTextAtlas(found->second);
  }

  void addTextAtlas(SkinObjectId object, PreparedSkinTextAtlas atlas) {
    textAtlasesByObject_.emplace(object, atlas.id);
    atlases_.emplace(atlas.id, std::move(atlas));
  }

  void addPomyuChara(PreparedPomyuCharaResource resource) {
    pomyuCharas_.emplace(resource.object, std::move(resource));
  }

  const PreparedPomyuCharaResource *
  findPomyuChara(SkinObjectId object) const noexcept override {
    const auto found = pomyuCharas_.find(object);
    return found == pomyuCharas_.end() ? nullptr : &found->second;
  }

private:
  std::map<SkinResourceId, PreparedSkinResource> images_;
  std::map<int, SkinResourceId> builtinImages_;
  std::map<SkinTextAtlasId, PreparedSkinTextAtlas> atlases_;
  std::map<SkinObjectId, SkinTextAtlasId> textAtlasesByObject_;
  std::map<SkinObjectId, PreparedPomyuCharaResource> pomyuCharas_;
};

class FakeMovies final : public SkinPreparedMovieView {
public:
  void addMovie(SkinMovieResource resource, int width, int height,
                std::int64_t durationMillis) {
    PreparedSkinMovie prepared{
        .resource = std::move(resource),
        .handle = SkinMoviePlayerHandle{++nextHandle_},
        .width = width,
        .height = height,
        .durationMillis = durationMillis};
    movies_.emplace(prepared.resource.id, std::move(prepared));
  }

  const PreparedSkinMovie *
  findMovie(SkinResourceId id) const noexcept override {
    ++findCalls;
    const auto found = movies_.find(id);
    return found == movies_.end() ? nullptr : &found->second;
  }

  mutable std::size_t findCalls = 0;

private:
  std::uint64_t nextHandle_ = 0;
  std::map<SkinResourceId, PreparedSkinMovie> movies_;
};

class FakeState final : public ISkinFrameState {
public:
  SkinPropertyLookup<bool>
  booleanProperty(const SkinBuiltinPropertySelector &selector) override {
    ++booleanCalls;
    accessOrder.push_back(1'000 + (std::holds_alternative<int>(selector.value)
                                       ? std::get<int>(selector.value)
                                       : -1));
    if (const auto *id = std::get_if<int>(&selector.value)) {
      if (const auto found = booleanResults.find(*id);
          found != booleanResults.end()) return found->second;
    }
    return booleanResult;
  }
  SkinPropertyLookup<std::int64_t>
  integerProperty(const SkinBuiltinPropertySelector &,
                  SkinIntegerPropertyDomain) override {
    return integerResult;
  }
  SkinPropertyLookup<double>
  floatProperty(const SkinBuiltinPropertySelector &,
                SkinFloatPropertyDomain) override {
    ++floatCalls;
    return floatResult;
  }
  SkinPropertyLookup<std::string_view>
  stringProperty(const SkinBuiltinPropertySelector &) override {
    return stringResult;
  }
  SkinPropertyLookup<SkinRuntimeOffset> offsetProperty(int id) override {
    accessOrder.push_back(3'000 + id);
    const auto found = offsets.find(id);
    return found == offsets.end() ? SkinPropertyLookup<SkinRuntimeOffset>{}
                                  : found->second;
  }
  [[nodiscard]] SkinLaneCoverStateView
  laneCoverState() const noexcept override {
    return laneCoverResult;
  }
  std::int64_t
  timerProperty(const SkinBuiltinPropertySelector &selector) override {
    ++timerCalls;
    const int id = std::holds_alternative<int>(selector.value)
                       ? std::get<int>(selector.value)
                       : -1;
    accessOrder.push_back(2'000 + id);
    if (timerSequenceIndex < timerSequence.size()) {
      return timerSequence[timerSequenceIndex++];
    }
    if (const auto found = timerResults.find(id); found != timerResults.end()) {
      return found->second;
    }
    return timerResult;
  }
  std::span<const SkinProjectedNoteView>
  projectedNotes() const noexcept override {
    return notes;
  }
  std::span<const SkinProjectedLongNoteView>
  projectedLongNotes() const noexcept override {
    return longNotes;
  }
  std::span<const SkinProjectedLineView>
  projectedLines() const noexcept override {
    return lines;
  }
  SkinGameplayGraphStateView gameplayGraphState() const noexcept override {
    return graphResult;
  }
  SkinGaugeStateView gaugeState() const noexcept override {
    return gaugeResult;
  }
  SkinJudgeStateView judgeState(int) const noexcept override {
    return judgeResult;
  }
  SkinNoteExpansionStateView noteExpansionState() const noexcept override {
    ++noteExpansionCalls;
    return noteExpansionResult;
  }
  SkinPracticeStateView practiceState() const noexcept override {
    return practiceResult;
  }
  bool stagePracticeVisibleItemCount(int count) override {
    stagedPracticeVisibleItemCount = count;
    return stagePracticeVisibleItemCountResult;
  }
  std::uint64_t frameSerial() const noexcept override { return capturedSerial; }

  std::vector<SkinProjectedNoteView> notes;
  std::vector<SkinProjectedLongNoteView> longNotes;
  std::vector<SkinProjectedLineView> lines;
  SkinGameplayGraphStateView graphResult;
  SkinGaugeStateView gaugeResult;
  SkinJudgeStateView judgeResult;
  SkinNoteExpansionStateView noteExpansionResult;
  SkinPracticeStateView practiceResult;
  SkinLaneCoverStateView laneCoverResult;
  SkinPropertyLookup<bool> booleanResult;
  std::map<int, SkinPropertyLookup<bool>> booleanResults;
  SkinPropertyLookup<std::int64_t> integerResult;
  SkinPropertyLookup<double> floatResult;
  SkinPropertyLookup<std::string_view> stringResult;
  std::int64_t timerResult = INT64_MIN;
  std::map<int, std::int64_t> timerResults;
  std::vector<std::int64_t> timerSequence;
  std::size_t timerSequenceIndex = 0;
  std::size_t booleanCalls = 0;
  std::size_t timerCalls = 0;
  std::size_t floatCalls = 0;
  mutable std::size_t noteExpansionCalls = 0;
  std::map<int, SkinPropertyLookup<SkinRuntimeOffset>> offsets;
  std::vector<int> accessOrder;
  std::uint64_t capturedSerial = 1;
  std::optional<int> stagedPracticeVisibleItemCount;
  bool stagePracticeVisibleItemCountResult = true;
};

class FakeGaugeRandom final : public ISkinGaugeRandomSource {
public:
  std::optional<std::uint32_t>
  next(SkinObjectId object, std::uint64_t animationEpoch,
       std::uint32_t exclusiveUpperBound) override {
    ++calls;
    lastObject = object;
    lastEpoch = animationEpoch;
    lastUpperBound = exclusiveUpperBound;
    return value;
  }

  std::optional<std::uint32_t> value;
  std::size_t calls = 0;
  SkinObjectId lastObject = 0;
  std::uint64_t lastEpoch = 0;
  std::uint32_t lastUpperBound = 0;
};

SkinObjectDefinition imageObject(SkinObjectId id, SkinResourceId resource,
                                 bool critical) {
  SkinSpriteFrames sprite;
  sprite.resource = resource;
  sprite.frames = {{.x = 0, .y = 0, .w = 10, .h = 10}};
  return {.id = id,
          .authoredName = "image-" + std::to_string(id),
          .payload = SkinImageObject{.orderedStates = {std::move(sprite)}},
          .authoredOrdinal = id,
          .critical = critical};
}

std::vector<SkinSourceRect> glyphRegions(int glyphCount, int row = 0) {
  std::vector<SkinSourceRect> result;
  result.reserve(static_cast<std::size_t>(glyphCount));
  for (int glyph = 0; glyph < glyphCount; ++glyph) {
    result.push_back({.x = glyph * 10, .y = row * 20, .w = 10, .h = 20});
  }
  return result;
}

SkinSpriteFrames glyphSprite(SkinResourceId resource,
                             std::vector<SkinSourceRect> frames,
                             int cycleMillis = 0) {
  return {.resource = resource,
          .frames = std::move(frames),
          .cycleMillis = cycleMillis};
}

SkinDestination destination(SkinObjectId object, std::uint32_t ordinal,
                            double x) {
  SkinDestinationBody body;
  body.loop = -1;
  body.authoredOrdinal = ordinal;
  body.frames = {
      {.timeMillis = 0, .x = x, .y = 20.0, .width = 40.0, .height = 30.0}};
  return {.object = object, .presentation = std::move(body)};
}

PlaySkinViewport viewport() {
  return evaluatePlaySkinViewport(
      {.width = 1280.0, .height = 720.0},
      {.x = 0.0, .y = 0.0, .width = 1280.0, .height = 720.0}, {});
}

SkinFrameEvaluationResult
evaluate(Skin2DRenderer &renderer, RuntimeHarness &runtime,
         ValidatedBeatorajaSkinModel &model, const FakeResources &resources,
         FakeState &state, std::uint64_t serial = 1,
         std::int64_t visualTimeMicros = 0,
         const BeatorajaSkinConfiguration *configured = nullptr,
         std::optional<std::uint64_t> capturedSerial = std::nullopt,
         ISkinGaugeRandomSource *gaugeRandomSource = nullptr,
         std::uint64_t sessionSerial = 1,
         bool markProcessedNotes = false,
         const PlaySkinViewport *requestedViewport = nullptr,
         const SkinPreparedMovieView *movies = nullptr,
         const MusicSelectSongListFrame *musicSelectSongList = nullptr,
         skin::SkinSafetyPolicy safetyPolicy = skin::SkinSafetyPolicy(),
         std::optional<UiLogicalPoint> pointerUiPosition = {}) {
  static const BeatorajaSkinConfiguration emptyConfiguration;
  const auto &configuration = configured ? *configured : emptyConfiguration;
  const auto defaultViewport = viewport();
  const auto &playViewport =
      requestedViewport != nullptr ? *requestedViewport : defaultViewport;
  state.capturedSerial = capturedSerial.value_or(serial);
  return renderer.evaluateFrame({.frameSerial = serial,
                                 .sessionSerial = sessionSerial,
                                 .visualTimeMicros = visualTimeMicros,
                                 .model = model,
                                 .configuration = configuration,
                                 .resources = resources,
                                 .movies = movies,
                                 .viewport = playViewport,
                                 .runtime = &runtime.runtime(),
                                 .state = state,
                                 .markProcessedNotes = markProcessedNotes,
                                 .safetyPolicy = safetyPolicy,
                                 .gaugeRandomSource = gaugeRandomSource,
                                 .musicSelectSongList = musicSelectSongList,
                                 .pointerUiPosition = pointerUiPosition});
}

void testMusicSelectSongListLowersSelectedBarStateAndPublishesHit() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  SkinImageObject barImage;
  barImage.definitionKind = SkinImageDefinitionKind::ImageSet;
  for (int value = 0; value < 7; ++value) {
    const SkinResourceId resource = static_cast<SkinResourceId>(100 + value);
    resources.addImage(resource, {.x = 0, .y = 0, .w = 10, .h = 10});
    barImage.orderedStates.push_back(
        {.resource = resource,
         .frames = {{.x = 0, .y = 0, .w = 10, .h = 10}}});
  }
  resources.addImage(200, {.x = 0, .y = 0, .w = 10, .h = 10});
  SkinSongListPresentation barPresentation{
      .object = 2,
      .destination = destination(2, 1, 100.0).presentation};
  SkinSongListPresentation labelPresentation{
      .object = 3,
      .destination = destination(3, 2, 5.0).presentation};
  SkinSongListObject songList{
      .position = 1,
      .center = 1,
      .clickable = {1},
      .listOn = {{}, barPresentation},
      .label = {{}, labelPresentation},
  };
  ValidatedBeatorajaSkinModel model;
  model.model.header.type = 5;
  model.model.objects = {
      {.id = 1,
       .authoredName = "song-list",
       .payload = std::move(songList),
       .authoredOrdinal = 7,
       .critical = true},
      {.id = 2,
       .authoredName = "bar-image",
       .payload = std::move(barImage),
       .authoredOrdinal = 1},
      imageObject(3, 200, false),
  };
  model.model.destinations = {destination(1, 7, 0.0)};
  model.model.destinations.front().presentation.frames.clear();
  MusicSelectSongListFrame frame;
  frame.bars = {{.kind = MusicSelectBarKind::Song,
                 .title = "query",
                 .exists = true,
                 .featureFlags = MusicSelectFeatureRandom}};
  const auto evaluated = evaluate(renderer, runtime, model, resources, state,
                                  1, 0, nullptr, std::nullopt, nullptr, 1,
                                  false, nullptr, nullptr, &frame);
  expect(evaluated.submitReady.has_value() &&
             evaluated.submitReady->commands.size() == 2,
         "SkinBar keeps its constructor destination when the authored "
         "song-list wrapper has no destination frames");
  if (evaluated.submitReady && evaluated.submitReady->commands.size() == 2) {
    const auto *bar = std::get_if<SkinTexturedQuadCommand>(
        &evaluated.submitReady->commands[0].payload);
    const auto *label = std::get_if<SkinTexturedQuadCommand>(
        &evaluated.submitReady->commands[1].payload);
    expect(bar != nullptr && bar->resource == 100,
           "SongBar maps to image-set state zero");
    expect(bar != nullptr && label != nullptr &&
               bar->vertices[0].x == 100.0F &&
               label->vertices[0].x == 105.0F &&
               label->vertices[0].y == bar->vertices[0].y - 50.0F,
           "position one offsets relative children by the bar height without "
           "moving the bar image");
  }
  expect(evaluated.interactionLayout.has_value(),
         "SkinBar publishes its immutable pointer layout");
  if (evaluated.interactionLayout) {
    const auto playViewport = viewport();
    const UiLogicalPoint point{
        .x = static_cast<float>(playViewport.authoredToUi.m00 * 110.0 +
                                playViewport.authoredToUi.m01 * 30.0 +
                                playViewport.authoredToUi.tx),
        .y = static_cast<float>(playViewport.authoredToUi.m10 * 110.0 +
                                playViewport.authoredToUi.m11 * 30.0 +
                                playViewport.authoredToUi.ty)};
    const auto hit = evaluated.interactionLayout->musicSelectBarAt(point);
    expect(hit && hit->row == 1 && hit->barIndex == 0 &&
               hit->authoredOrdinal == 7,
           "position one leaves pointer geometry at the authored bar region");
  }

  // JsonSelectSkinObjectLoader drops a failed nested child without dropping
  // the SkinBar that owns it.  The valid bar image must stay visible.
  model.model.objects[2].payload = SkinBlankObject{};
  const auto omittedChild = evaluate(renderer, runtime, model, resources,
                                     state, 2, 0, nullptr, std::nullopt,
                                     nullptr, 1, false, nullptr, nullptr,
                                     &frame);
  expect(omittedChild.submitReady &&
             omittedChild.submitReady->commands.size() == 1 &&
             omittedChild.diagnostics.empty(),
         "a failed optional SkinBar child does not suppress its chart row");
}

void testMusicSelectDistributionGraphLowersDescendingSourceSegments() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;

  SkinImageObject barImage;
  barImage.definitionKind = SkinImageDefinitionKind::ImageSet;
  for (int value = 0; value < 7; ++value) {
    const SkinResourceId resource = static_cast<SkinResourceId>(100 + value);
    resources.addImage(resource, {.x = 0, .y = 0, .w = 10, .h = 10});
    barImage.orderedStates.push_back(
        {.resource = resource,
         .frames = {{.x = 0, .y = 0, .w = 10, .h = 10}}});
  }

  std::vector<SkinSourceRect> graphFrames;
  for (int stateIndex = 0; stateIndex < 11; ++stateIndex) {
    graphFrames.push_back(
        {.x = stateIndex, .y = 0, .w = 1, .h = 1});
  }
  resources.addImageAtlas(300, graphFrames, 11, 1);
  SkinSelectDistributionGraphObject graph;
  graph.sprite = {.resource = 300, .frames = std::move(graphFrames)};

  SkinSongListObject songList{
      .center = 0,
      .listOn = {{.object = 2,
                  .destination = destination(2, 1, 100.0).presentation}},
      .graph = SkinSongListPresentation{
          .object = 4,
          .destination = destination(4, 2, 5.0).presentation},
  };
  ValidatedBeatorajaSkinModel model;
  model.model.header.type = 5;
  model.model.objects = {
      {.id = 1,
       .authoredName = "song-list",
       .payload = std::move(songList),
       .authoredOrdinal = 7,
       .critical = true},
      {.id = 2,
       .authoredName = "bar-image",
       .payload = std::move(barImage),
       .authoredOrdinal = 1},
      {.id = 4,
       .authoredName = "folder-graph",
       .payload = std::move(graph),
       .authoredOrdinal = 2},
  };
  model.model.destinations = {destination(1, 7, 0.0)};

  MusicSelectSongListFrame frame;
  MusicSelectBarFrame folder{.kind = MusicSelectBarKind::Folder,
                             .title = "folder"};
  folder.folderLampCounts[10] = 1;
  folder.folderLampCounts[5] = 3;
  frame.bars = {std::move(folder)};
  const auto evaluated = evaluate(renderer, runtime, model, resources, state,
                                  1, 0, nullptr, std::nullopt, nullptr, 1,
                                  false, nullptr, nullptr, &frame);
  expect(evaluated.submitReady.has_value() &&
             evaluated.submitReady->commands.size() == 3,
         "folder graph lowers its bar followed by two non-empty segments");
  if (!evaluated.submitReady || evaluated.submitReady->commands.size() != 3) {
    return;
  }
  const auto *high = std::get_if<SkinTexturedQuadCommand>(
      &evaluated.submitReady->commands[1].payload);
  const auto *low = std::get_if<SkinTexturedQuadCommand>(
      &evaluated.submitReady->commands[2].payload);
  expect(high != nullptr && low != nullptr && high->resource == 300 &&
             low->resource == 300 && high->vertices[0].x == 105.0F &&
             high->vertices[2].x == 115.0F &&
             low->vertices[0].x == 115.0F &&
             low->vertices[2].x == 145.0F,
         "distribution segments draw from index 10 down with proportional "
         "destination widths");
  expect(high != nullptr && low != nullptr && high->vertices[0].u >
                                                  low->vertices[0].u,
         "descending graph segments retain their distinct source states");

  for (const int cellCount : {12, 29, 23, 57, 10, 27}) {
    for (const bool nested : {false, true}) {
      auto trailingModel = model;
      const bool normal = cellCount == 12 || cellCount == 23 || cellCount == 10;
      const int states = normal ? 11 : 28;
      auto &trailingGraph = std::get<SkinSelectDistributionGraphObject>(
          trailingModel.model.objects[2].payload);
      trailingGraph.type = normal ? SkinSelectDistributionGraphType::Normal
                                 : SkinSelectDistributionGraphType::Judge;
      trailingGraph.sprite.frames.clear();
      trailingGraph.sprite.resource = 500 + cellCount;
      trailingGraph.sprite.cycleMillis = 100;
      for (int cell = 0; cell < cellCount; ++cell) {
        trailingGraph.sprite.frames.push_back({.x = cell, .w = 1, .h = 1});
      }
      auto trailingResources = resources;
      trailingResources.addImageAtlas(500 + cellCount, trailingGraph.sprite.frames, cellCount, 1);
      if (!nested) trailingModel.model.destinations = {destination(4, 2, 5.0)};
      for (auto &root : trailingModel.model.destinations) root.presentation.loop = 0;
      auto &trailingList = std::get<SkinSongListObject>(trailingModel.model.objects[0].payload);
      for (auto &bar : trailingList.listOn) bar.destination.loop = 0;
      trailingList.graph->destination.loop = 0;
      auto trailingFrame = frame;
      trailingFrame.bars[0].folderRankCounts[27] = 1;
      trailingFrame.bars[0].folderRankCounts[5] = 3;
      Skin2DRenderer trailingRenderer;
      RuntimeHarness trailingRuntime;
      const auto trailing = evaluate(
          trailingRenderer, trailingRuntime, trailingModel, trailingResources, state, 1,
          75'000, nullptr, std::nullopt, nullptr, 1, false, nullptr, nullptr,
          &trailingFrame);
      const std::size_t expected = (nested ? 1U : 0U) +
                                   (cellCount >= states ? 2U : 0U);
      expect(trailing.submitReady && trailing.submitReady->commands.size() == expected,
             "standalone and nested graphs floor complete frames and reject only empty grids");
      if (!trailing.submitReady || trailing.submitReady->commands.size() != expected) {
        std::cerr << "graph cells=" << cellCount << " nested=" << nested
                  << " commands=" << (trailing.submitReady ? trailing.submitReady->commands.size() : 999)
                  << " expected=" << expected << '\n';
        for (const auto &entry : trailing.diagnostics) std::cerr << entry.code << ": " << entry.message << '\n';
      }
      if (cellCount >= states && trailing.submitReady &&
          trailing.submitReady->commands.size() == expected) {
        const auto *segment = std::get_if<SkinTexturedQuadCommand>(
            &trailing.submitReady->commands[nested ? 1 : 0].payload);
        const float expectedSource = static_cast<float>(
            states - 1 + (cellCount > states * 2 ? states : 0)) / cellCount;
        expect(segment && std::abs(segment->vertices[0].u - expectedSource) < 0.00001F,
               "trailing graph cells do not affect state or animation frame selection");
      }
    }
  }

  std::vector<SkinSourceRect> judgeFrames;
  for (int stateIndex = 0; stateIndex < 28; ++stateIndex) {
    judgeFrames.push_back(
        {.x = stateIndex, .y = 0, .w = 1, .h = 1});
  }
  resources.addImageAtlas(301, judgeFrames, 28, 1);
  auto &judge = std::get<SkinSelectDistributionGraphObject>(
      model.model.objects[2].payload);
  judge.type = SkinSelectDistributionGraphType::Judge;
  judge.sprite = {.resource = 301, .frames = std::move(judgeFrames)};
  frame.bars[0].folderLampCounts = {};
  frame.bars[0].folderLampCounts[0] = 8;
  frame.bars[0].folderRankCounts[27] = 1;
  frame.bars[0].folderRankCounts[0] = 3;
  const auto judged = evaluate(renderer, runtime, model, resources, state, 2,
                               0, nullptr, std::nullopt, nullptr, 1, false,
                               nullptr, nullptr, &frame);
  expect(judged.submitReady.has_value() &&
             judged.submitReady->commands.size() == 3,
         "judge distribution uses all twenty-eight source rank states");
  if (!judged.submitReady || judged.submitReady->commands.size() != 3) {
    return;
  }
  const auto *highestRank = std::get_if<SkinTexturedQuadCommand>(
      &judged.submitReady->commands[1].payload);
  const auto *lowestRank = std::get_if<SkinTexturedQuadCommand>(
      &judged.submitReady->commands[2].payload);
  expect(highestRank != nullptr && lowestRank != nullptr &&
             highestRank->resource == 301 && lowestRank->resource == 301 &&
             highestRank->vertices[0].x == 105.0F &&
             highestRank->vertices[2].x == 110.0F &&
             lowestRank->vertices[0].x == 110.0F &&
             lowestRank->vertices[2].x == 125.0F &&
             highestRank->vertices[0].u > lowestRank->vertices[0].u,
         "rank segments use the lamp total as their denominator, including "
         "while background rank counts are incomplete");

  model.model.destinations = {destination(4, 8, 5.0)};
  const auto standalone = evaluate(renderer, runtime, model, resources, state, 3,
                                   0, nullptr, std::nullopt, nullptr, 1, false,
                                   nullptr, nullptr, &frame);
  expect(standalone.submitReady && standalone.submitReady->commands.size() == 2,
         "a standalone rank graph reads the selected DirectoryBar status");
  if (standalone.submitReady && standalone.submitReady->commands.size() == 2) {
    const auto &segment = std::get<SkinTexturedQuadCommand>(
        standalone.submitReady->commands.front().payload);
    expect(segment.vertices[0].x == 5.0F && segment.vertices[2].x == 10.0F,
           "standalone rank graphs also divide by the folder lamp total");
  }
  frame.bars[0].folderLampCounts = {};
  const auto empty = evaluate(renderer, runtime, model, resources, state, 4,
                              0, nullptr, std::nullopt, nullptr, 1, false,
                              nullptr, nullptr, &frame);
  expect(empty.submitReady && empty.submitReady->commands.empty(),
         "a folder with no lamp counts draws no rank distribution");
}

void testPomyuCharaSelectsPreparedTimersFramesAndOrderedLayers() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect ordinaryRegion{.x = 0, .y = 0, .w = 10, .h = 10};
  resources.addImage(1, ordinaryRegion);
  resources.addImage(3, ordinaryRegion);

  PreparedPomyuCharaResource pomyu;
  pomyu.object = 2;
  pomyu.relativePlacement = true;
  pomyu.coordinateWidth = 100;
  pomyu.coordinateHeight = 100;
  for (int timer = 0; timer < 8; ++timer) {
    const int frameMillis = (timer + 1) * 10;
    const SkinResourceId resource = static_cast<SkinResourceId>(100 + timer);
    resources.addImageAtlas(
        resource,
        {{.x = 0, .y = timer, .w = 10, .h = 10},
         {.x = 10, .y = timer, .w = 10, .h = 10}},
        40, 20);
    pomyu.animations.push_back(
        {.motion = timer,
         .builtinTimerId = 900 + timer,
         .frameMillis = frameMillis,
         .cycleMillis = frameMillis * 2,
         .loopStartFrame = 0,
         .frames = {{.resource = resource,
                     .region = {.x = 0, .y = timer, .w = 10, .h = 10},
                     .x = 10,
                     .y = 20,
                     .width = 30,
                     .height = 40},
                    {.resource = resource,
                     .region = {.x = 10, .y = timer, .w = 10, .h = 10},
                     .x = 10,
                     .y = 20,
                     .width = 30,
                     .height = 40}}});
  }
  resources.addImageAtlas(
      200,
      {{.x = 0, .y = 10, .w = 20, .h = 10},
       {.x = 20, .y = 10, .w = 20, .h = 10}},
      40, 20);
  pomyu.animations.insert(
      pomyu.animations.begin() + 1,
      {.motion = 0,
       .builtinTimerId = 900,
       .frameMillis = 10,
       .cycleMillis = 20,
       .loopStartFrame = 0,
       .frames = {{.resource = 200,
                   .region = {.x = 0, .y = 10, .w = 20, .h = 10},
                   .x = 10,
                   .y = 20,
                   .width = 30,
                   .height = 40},
                  {.resource = 200,
                   .region = {.x = 20, .y = 10, .w = 20, .h = 10},
                   .x = 10,
                   .y = 20,
                   .width = 30,
                   .height = 40}}});
  resources.addPomyuChara(std::move(pomyu));

  ValidatedBeatorajaSkinModel model;
  model.model.resources = {
      SkinImageResource{.id = 1, .authoredName = "before"},
      SkinImageResource{.id = 3, .authoredName = "after"}};
  model.model.objects = {
      imageObject(1, 1, true),
      {.id = 2,
       .authoredName = "pomyu",
       .payload = SkinPmCharaObject{.source = 99, .type = 0},
       .authoredOrdinal = 2,
       .critical = true},
      imageObject(3, 3, true)};
  model.model.destinations = {destination(1, 10, 10.0),
                              destination(2, 20, 100.0),
                              destination(3, 30, 350.0)};
  for (auto &presented : model.model.destinations) {
    presented.presentation.loop = 0;
  }
  model.model.destinations[1].presentation.frames.front().y = 100.0;
  model.model.destinations[1].presentation.frames.front().width = 200.0;
  model.model.destinations[1].presentation.frames.front().height = 100.0;

  FakeState state;
  for (int timer = 0; timer < 8; ++timer) {
    state.timerResults.clear();
    for (int id = 900; id <= 907; ++id) {
      state.timerResults.emplace(id, INT64_MIN);
    }
    state.timerResults[900 + timer] = 0;
    const int frameMillis = (timer + 1) * 10;
    const auto result = evaluate(renderer, runtime, model, resources, state,
                                 static_cast<std::uint64_t>(timer + 1),
                                 static_cast<std::int64_t>(frameMillis + 1) *
                                     1'000);
    expect(result.submitReady.has_value(),
           "Pomyu timer selection prepares a complete command buffer");
    if (!result.submitReady) {
      continue;
    }
    const auto &commands = result.submitReady->commands;
    const std::size_t pomyuCommandCount = timer == 0 ? 2U : 1U;
    expect(commands.size() == pomyuCommandCount + 2 &&
               std::get<SkinTexturedQuadCommand>(commands.front().payload)
                       .resource == 1 &&
               std::get<SkinTexturedQuadCommand>(commands.back().payload)
                       .resource == 3,
           "Pomyu layers remain between surrounding authored destinations");
    if (commands.size() != pomyuCommandCount + 2) {
      continue;
    }
    const auto &firstPomyu =
        std::get<SkinTexturedQuadCommand>(commands[1].payload);
    expect(firstPomyu.resource == static_cast<SkinResourceId>(100 + timer),
           "each pinned Pomyu timer selects its own prepared resource");
    expect(firstPomyu.vertices[0].u < firstPomyu.vertices[1].u &&
               firstPomyu.vertices[3].u < firstPomyu.vertices[2].u,
           "Pomyu source rectangles preserve left-to-right orientation");
    expect(std::abs(firstPomyu.vertices[1].x -
                    firstPomyu.vertices[0].x - 60.0F) < 0.0001F &&
               std::abs(std::abs(firstPomyu.vertices[3].y -
                                 firstPomyu.vertices[0].y) -
                        40.0F) < 0.0001F,
           "Pomyu CHP placement scales inside the authored base rectangle");
    expect(std::abs(firstPomyu.vertices[0].u - 0.25F) < 0.0001F &&
               std::abs(firstPomyu.vertices[1].u - 0.5F) < 0.0001F,
           "timer progress advances to the second prepared Pomyu frame");
    if (timer == 0) {
      expect(std::get<SkinTexturedQuadCommand>(commands[2].payload).resource ==
                 200,
             "Pattern and Texture Pomyu layers retain CHP draw order");
    }
  }
}

void testMovieCommandsPreserveTimingDestinationStateAndMixedOrdering() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  resources.addImage(3, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeMovies movies;
  movies.addMovie(SkinMovieResource{
                      .id = 2,
                      .virtualPath = "movie.MP4",
                      .timer = SkinTimerPropertyId{1},
                      .authoredOrdinal = 2},
                  80, 40, 1'000);

  FakeState state;
  state.timerSequence = {1'200'000, 1'200'000};
  ValidatedBeatorajaSkinModel model;
  model.model.resources = {
      SkinImageResource{.id = 1, .authoredName = "before"},
      SkinMovieResource{.id = 2,
                        .virtualPath = "movie.MP4",
                        .timer = SkinTimerPropertyId{1},
                        .authoredOrdinal = 2},
      SkinImageResource{.id = 3, .authoredName = "after"}};
  model.model.timerProperties.push_back(
      {.id = SkinTimerPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 90},
       .authoredOrdinal = 1});
  model.model.objects = {imageObject(1, 1, true), imageObject(2, 2, true),
                         imageObject(3, 3, true)};
  auto before = destination(1, 10, 10.0);
  auto movie = destination(2, 20, 60.0);
  auto after = destination(3, 30, 110.0);
  before.presentation.loop = 10'000;
  movie.presentation.loop = 10'000;
  after.presentation.loop = 10'000;
  auto &movieBody = movie.presentation;
  movieBody.blend = SkinBlendMode::Additive;
  movieBody.filter = SkinFilterMode::Linear;
  movieBody.stretch = SkinStretchMode::KeepAspectRatioFitInner;
  movieBody.frames.front().rgba = {10, 20, 30, 40};
  movieBody.frames.front().clip =
      SkinSourceRect{.x = 3, .y = 4, .w = 20, .h = 10};
  std::get<SkinImageObject>(model.model.objects[1].payload)
      .orderedStates.front()
      .cycleMillis = 1'000;
  std::get<SkinImageObject>(model.model.objects[1].payload)
      .orderedStates.front()
      .timer = SkinTimerPropertyId{1};
  auto &ordinaryState =
      std::get<SkinImageObject>(model.model.objects[0].payload)
          .orderedStates.front();
  ordinaryState.cycleMillis = 1'000;
  ordinaryState.timer = SkinTimerPropertyId{1};
  model.model.destinations = {std::move(before), std::move(movie),
                              std::move(after)};

  const auto result = evaluate(renderer, runtime, model, resources, state, 1,
                               2'500'000, nullptr, std::nullopt, nullptr, 1,
                               false, nullptr, &movies);
  expect(result.submitReady && result.submitReady->commands.size() == 3 &&
             std::holds_alternative<SkinTexturedQuadCommand>(
                 result.submitReady->commands[0].payload) &&
             std::holds_alternative<SkinMovieCommand>(
                 result.submitReady->commands[1].payload) &&
             std::holds_alternative<SkinTexturedQuadCommand>(
                 result.submitReady->commands[2].payload) &&
             state.timerSequenceIndex == 2,
         "adjacent image and movie commands preserve exact authored ordering "
         "while only the ordinary image consumes its timer");
  if (!result.submitReady || result.submitReady->commands.size() != 3 ||
      !std::holds_alternative<SkinMovieCommand>(
          result.submitReady->commands[1].payload)) {
    return;
  }
  const auto &command =
      std::get<SkinMovieCommand>(result.submitReady->commands[1].payload);
  expect(command.resource == 2 && command.sourceTimeMillis == 2'500 &&
             command.geometry.clip && command.geometry.clip->x == 3.0 &&
             command.geometry.clip->y == 4.0 &&
             command.geometry.clip->width == 20.0 &&
             command.geometry.clip->height == 10.0 &&
             command.geometry.rgba[0] == 10.0F / 255.0F &&
             command.geometry.rgba[3] == 40.0F / 255.0F &&
             command.geometry.blend == SkinBlendMode::Additive &&
             command.geometry.filter == SkinFilterMode::Linear &&
             command.geometry.stretch ==
                 SkinStretchMode::KeepAspectRatioFitInner &&
             command.state.blend == SkinBlendMode::Additive &&
             command.state.filter == SkinFilterMode::Linear,
         "movie commands ignore image timer/cycle metadata while retaining "
         "destination crop, tint, blend, filter, and stretch");

  state.timerSequenceIndex = 0;
  state.timerSequence = {2'400'000, 2'400'000};
  const auto reset = evaluate(renderer, runtime, model, resources, state, 2,
                              2'500'000, nullptr, std::nullopt, nullptr, 1,
                              false, nullptr, &movies);
  expect(reset.submitReady && reset.submitReady->commands.size() == 3 &&
             std::get<SkinMovieCommand>(reset.submitReady->commands[1].payload)
                     .sourceTimeMillis == 2'500 &&
             state.timerSequenceIndex == 2,
         "JSON/LR2-shaped movie timer declarations are never read and the "
         "player alone applies its own duration loop while ordinary image "
         "timers remain active");
  expect(movies.findCalls > 0,
         "frame evaluation performs only prepared movie identity lookups and cannot load or decode sources");
}

void testStaticBuiltinFrameDoesNotRequireLuaRuntime() {
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.integerResult = {.value = 0, .supported = true};
  state.capturedSerial = 1;
  ValidatedBeatorajaSkinModel model;
  auto object = imageObject(1, 1, true);
  std::get<SkinImageObject>(object.payload).stateIndex =
      SkinIntegerPropertyId{1};
  model.model.integerProperties.push_back(
      {.id = SkinIntegerPropertyId{1},
       .domain = SkinIntegerPropertyDomain::ImageIndex,
       .source = SkinBuiltinPropertySelector{.value = 42},
       .authoredOrdinal = 1});
  model.model.objects.push_back(std::move(object));
  model.model.destinations.push_back(destination(1, 1, 10.0));
  static const BeatorajaSkinConfiguration configuration;
  const auto result = renderer.evaluateFrame(
      {.frameSerial = 1,
       .sessionSerial = 1,
       .model = model,
       .configuration = configuration,
       .resources = resources,
       .viewport = viewport(),
       .runtime = nullptr,
       .state = state});
  expect(result.submitReady && result.submitReady->commands.size() == 1 &&
             result.diagnostics.empty() && state.integerResult.supported,
         "static built-in frame evaluates without constructing a Lua runtime");
}

bool hasDiagnostic(const SkinFrameEvaluationResult &result,
                   std::string_view code);

void testCapturedFrameSerialMustMatchCallbacksAndProjection() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  const auto result =
      evaluate(renderer, runtime, model, resources, state, 8, 0, nullptr, 7);
  expect(!result.submitReady &&
             hasDiagnostic(result, "skin.renderer.frame.serial"),
         "stale projection snapshot is rejected before frame evaluation");
}

void testOffsetSentinelAndSourceAwarePrecedence() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.offsets.emplace(7, SkinPropertyLookup<SkinRuntimeOffset>{.value = {.x = 10},
                                                            .supported = true});
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {imageObject(1, 1, true)};
  auto presented = destination(1, 10, 10.0);
  presented.presentation.offsetIds = {0, -9, 200, 7};
  model.model.destinations = {std::move(presented)};

  const auto dynamic = evaluate(renderer, runtime, model, resources, state, 1);
  expect(
      dynamic.submitReady && dynamic.submitReady->commands.size() == 1,
      "nonpositive offset sentinels are ignored and dynamic offset resolves");
  if (dynamic.submitReady && !dynamic.submitReady->commands.empty()) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        dynamic.submitReady->commands.front().payload);
    expect(quad.vertices.front().x == 20.0F,
           "frame-state offset is applied in authored space");
  }

  BeatorajaSkinConfiguration configuration;
  configuration.offsetsById.emplace(7, ConfigOffset{.x = 20});
  const auto configured = evaluate(renderer, runtime, model, resources, state,
                                   2, 0, &configuration);
  expect(configured.submitReady && configured.submitReady->commands.size() == 1,
         "declared configured offset remains renderable");
  if (configured.submitReady && !configured.submitReady->commands.empty()) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        configured.submitReady->commands.front().payload);
    expect(quad.vertices.front().x == 30.0F,
           "configured offset has explicit precedence over dynamic fallback");
  }
}

void testDuplicateOffsetsApplyOnceWithoutDroppingUniqueOffsets() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.offsets.emplace(7, SkinPropertyLookup<SkinRuntimeOffset>{
                               .value = {.x = 10}, .supported = true});
  state.offsets.emplace(9, SkinPropertyLookup<SkinRuntimeOffset>{
                               .value = {.x = 20}, .supported = true});
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {imageObject(1, 1, true)};
  auto presented = destination(1, 10, 100.0);
  presented.presentation.offsetIds = {0, 7, 7, -9, 200};
  model.model.destinations = {std::move(presented)};
  const auto checkX = [&](const SkinFrameEvaluationResult &result, float x) {
    expect(result.submitReady && result.submitReady->commands.size() == 1,
           "duplicate offsets keep a valid destination renderable");
    if (result.submitReady && result.submitReady->commands.size() == 1) {
      const auto &quad = std::get<SkinTexturedQuadCommand>(
          result.submitReady->commands.front().payload);
      expect(quad.vertices.front().x == x,
             "each valid offset ID contributes to geometry exactly once");
    }
  };
  checkX(evaluate(renderer, runtime, model, resources, state, 1), 110.0F);
  model.model.destinations.front().presentation.offsetIds = {7, 9, 7, 9};
  checkX(evaluate(renderer, runtime, model, resources, state, 2), 130.0F);
  BeatorajaSkinConfiguration configuration;
  configuration.offsetsById.emplace(7, ConfigOffset{.x = 30});
  checkX(evaluate(renderer, runtime, model, resources, state, 3, 0,
                  &configuration), 150.0F);
}

void testCriticalLuaCallbackFailureIsAlsoAtomic() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto callbackImage = imageObject(2, 1, true);
  std::get<SkinImageObject>(callbackImage.payload).stateIndex =
      SkinIntegerPropertyId{9};
  model.model.integerProperties.push_back(
      {.id = SkinIntegerPropertyId{9},
       .domain = SkinIntegerPropertyDomain::ImageIndex,
       .source = runtime.failCallback(),
       .authoredOrdinal = 1});
  model.model.objects = {imageObject(1, 1, true), std::move(callbackImage)};
  model.model.destinations = {destination(1, 10, 10.0),
                              destination(2, 20, 60.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(!result.submitReady,
         "critical Lua failure after a valid image discards local commands");
  expect(!result.diagnostics.empty(), "critical Lua failure is diagnosed");
}

void testBuiltinImageStateAndOutOfRangeFallback() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  resources.addImage(2, {.x = 10, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.integerResult = {.value = 1, .supported = true};
  ValidatedBeatorajaSkinModel model;
  auto object = imageObject(1, 1, true);
  auto &image = std::get<SkinImageObject>(object.payload);
  SkinSpriteFrames second;
  second.resource = 2;
  second.frames = {{.x = 10, .y = 0, .w = 10, .h = 10}};
  image.orderedStates.push_back(std::move(second));
  image.stateIndex = SkinIntegerPropertyId{7};
  model.model.integerProperties.push_back(
      {.id = SkinIntegerPropertyId{7},
       .domain = SkinIntegerPropertyDomain::ImageIndex,
       .source = SkinBuiltinPropertySelector{.value = 42},
       .authoredOrdinal = 1});
  model.model.objects.push_back(std::move(object));
  model.model.destinations.push_back(destination(1, 10, 10.0));

  const auto selected = evaluate(renderer, runtime, model, resources, state, 1);
  expect(selected.submitReady && selected.submitReady->commands.size() == 1 &&
             std::get<SkinTexturedQuadCommand>(
                 selected.submitReady->commands.front().payload)
                     .resource == 2,
         "built-in image index selects the matching ordered state");

  state.integerResult.value = 99;
  const auto fallback = evaluate(renderer, runtime, model, resources, state, 2);
  expect(fallback.submitReady && fallback.submitReady->commands.size() == 1 &&
             std::get<SkinTexturedQuadCommand>(
                 fallback.submitReady->commands.front().payload)
                     .resource == 1,
         "out-of-range nonnegative image state falls back to state zero");
}

void testDestinationConditionsStopAtFirstFalse() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  ValidatedBeatorajaSkinModel model;
  model.model.objects.push_back(imageObject(1, 1, true));
  auto presented = destination(1, 10, 10.0);
  for (unsigned id = 1; id <= 3; ++id) {
    model.model.booleanProperties.push_back({
        .id = SkinBooleanPropertyId{id},
        .source = SkinBuiltinPropertySelector{.value = int(id)},
        .authoredOrdinal = id,
    });
  }
  presented.presentation.conditions = {SkinBooleanPropertyId{1}, SkinBooleanPropertyId{2}};
  presented.presentation.drawCondition = SkinBooleanPropertyId{3};
  model.model.destinations.push_back(std::move(presented));
  std::uint64_t serial = 0;
  for (int reject : {1, 2, 3, 0}) {
    FakeState state;
    state.booleanResult = {.value = true, .supported = true};
    state.booleanResults[reject] = {.value = false, .supported = true};
    const auto result = evaluate(renderer, runtime, model, resources, state, ++serial);
    std::vector<int> expected{1001, 1002, 1003};
    if (reject) expected.resize(reject);
    expect(result.submitReady && result.diagnostics.empty() &&
               result.submitReady->commands.size() == (reject ? 0U : 1U) &&
               state.accessOrder == expected,
           "conditions and final draw callback run once in order until the first rejection");
  }
}

void testHiddenImageStillSelectsSourceAfterRuntimeSuppression() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.booleanResult = {.value = false, .supported = true};
  state.timerResult = 0;

  auto object = imageObject(1, 1, true);
  auto &sprite =
      std::get<SkinImageObject>(object.payload).orderedStates.front();
  sprite.cycleMillis = 100;
  sprite.timer = SkinTimerPropertyId{1};

  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties.push_back({
      .id = SkinBooleanPropertyId{1},
      .source = SkinBuiltinPropertySelector{.value = 10},
      .authoredOrdinal = 1,
  });
  model.model.timerProperties.push_back({
      .id = SkinTimerPropertyId{1},
      .source = SkinBuiltinPropertySelector{.value = 20},
      .authoredOrdinal = 2,
  });
  model.model.objects.push_back(std::move(object));
  auto presented = destination(1, 10, 10.0);
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty() &&
             state.accessOrder == std::vector<int>({1'010, 2'020, 2'020}),
         "runtime-hidden image still probes and reads its source timer after "
         "the false destination condition");
}

void testEmptyDestinationIsDroppedBeforeObjectStateResolution() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.booleanResult = {.supported = false};
  state.timerResult = 0;

  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties.push_back({
      .id = SkinBooleanPropertyId{1},
      .source = SkinBuiltinPropertySelector{.value = 10},
      .authoredOrdinal = 1,
  });
  model.model.timerProperties.push_back({
      .id = SkinTimerPropertyId{1},
      .source = SkinBuiltinPropertySelector{.value = 20},
      .authoredOrdinal = 2,
  });
  model.model.objects.push_back(imageObject(1, 1, true));
  auto presented = destination(1, 10, 10.0);
  presented.presentation.frames.clear();
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  presented.presentation.timer = SkinTimerPropertyId{1};
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty() && state.booleanCalls == 0 &&
             state.timerCalls == 0,
         "an empty destination is removed before it can resolve object state, "
         "matching Beatoraja Skin.prepare");
}

void testTimingDistributionGraphSkipsGameplayDestinationCallbacks() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties.push_back({
      .id = SkinBooleanPropertyId{1},
      .source = runtime.failCallback(),
      .authoredOrdinal = 1,
  });
  model.model.timerProperties.push_back({
      .id = SkinTimerPropertyId{1},
      .source = runtime.forbiddenTimerCallback(),
      .authoredOrdinal = 2,
  });
  model.model.objects.push_back(
      {.id = 1,
       .authoredName = "timing-distribution",
       .payload = SkinTimingDistributionGraphObject{},
       .authoredOrdinal = 1,
       .critical = true});
  auto presented = destination(1, 10, 10.0);
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  presented.presentation.timer = SkinTimerPropertyId{1};
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "gameplay timingdistributiongraph returns before destination callbacks and emits no commands");
}

void testTimingVisualizerSkipsResultDestinationCallbacks() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.header.type = 7;
  model.model.booleanProperties.push_back({
      .id = SkinBooleanPropertyId{1},
      .source = runtime.failCallback(),
      .authoredOrdinal = 1,
  });
  model.model.timerProperties.push_back({
      .id = SkinTimerPropertyId{1},
      .source = runtime.forbiddenTimerCallback(),
      .authoredOrdinal = 2,
  });
  model.model.objects.push_back(
      {.id = 1,
       .authoredName = "timing-visualizer",
       .payload = SkinTimingVisualizerObject{},
       .authoredOrdinal = 1,
       .critical = true});
  auto presented = destination(1, 10, 10.0);
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  presented.presentation.timer = SkinTimerPropertyId{1};
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "timingvisualizer is BMSPlayer-only and skips result destination "
         "callbacks");
}

void testTimingDistributionGraphSkipsCourseResult() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  const std::array<int, 301> distribution = [] {
    std::array<int, 301> result{};
    result[150] = 1;
    return result;
  }();
  state.graphResult.timingDistribution = distribution;
  state.graphResult.timingDistributionCenter = 150;
  ValidatedBeatorajaSkinModel model;
  model.model.header.type = 15;
  model.model.booleanProperties.push_back({
      .id = SkinBooleanPropertyId{1},
      .source = runtime.failCallback(),
      .authoredOrdinal = 1,
  });
  model.model.timerProperties.push_back({
      .id = SkinTimerPropertyId{1},
      .source = runtime.forbiddenTimerCallback(),
      .authoredOrdinal = 2,
  });
  model.model.objects.push_back(
      {.id = 1,
       .authoredName = "timing-distribution",
       .payload = SkinTimingDistributionGraphObject{},
       .authoredOrdinal = 1,
       .critical = true});
  auto presented = destination(1, 1, 10.0);
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  presented.presentation.timer = SkinTimerPropertyId{1};
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "timingdistributiongraph is MusicResult-only and skips course-result "
         "destination callbacks");
}

bool hasDiagnostic(const SkinFrameEvaluationResult &result,
                   std::string_view code) {
  return std::ranges::any_of(result.diagnostics, [&](const auto &diagnostic) {
    return diagnostic.code == code;
  });
}

void testCriticalFailureCannotExposePartialBuffer() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {imageObject(1, 1, true), imageObject(2, 99, true)};
  model.model.destinations = {destination(1, 10, 10.0),
                              destination(2, 20, 60.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(!result.submitReady,
         "critical resource failure cannot expose the first command");
  expect(hasDiagnostic(result, "skin.renderer.resource.missing"),
         "critical resource failure is diagnosed");
}

void testOptionalFailureSuppressesOnlyItsObject() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {imageObject(1, 1, true), imageObject(2, 99, false)};
  model.model.destinations = {destination(1, 10, 10.0),
                              destination(2, 20, 60.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "optional resource failure retains independent commands");
  expect(result.submitReady &&
             result.submitReady->commands.front().sourceObject == 1,
         "only the optional dependent command is suppressed");
}

void testProjectionOrdinalIrregularitiesNeverDiscardAGameplayFrame() {
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.notes = {{.submissionOrdinal = 2}, {.submissionOrdinal = 1}};
    ValidatedBeatorajaSkinModel model;
    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady &&
               !hasDiagnostic(result, "skin.renderer.projection.order"),
           "out-of-order internal projection ordinals do not discard a frame");
  }
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.notes = {{.submissionOrdinal = 1}};
    state.lines = {{.submissionOrdinal = 1}};
    ValidatedBeatorajaSkinModel model;
    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady &&
               !hasDiagnostic(result, "skin.renderer.projection.order"),
           "duplicate internal projection ordinals do not discard a frame");
  }
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.notes = {{.submissionOrdinal = 0}};
    ValidatedBeatorajaSkinModel model;
    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady &&
               !hasDiagnostic(result, "skin.renderer.projection.order"),
           "the native zero-based projection ordinal is valid");
  }
}

void testLargeProjectionDoesNotHitAnAppSpecificFrameLimit() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  // This exceeds the former app-defined 32,768-note gate.
  state.notes.resize(32'769);
  for (std::size_t index = 0; index < state.notes.size(); ++index) {
    state.notes[index].submissionOrdinal =
        static_cast<std::uint32_t>(index + 1);
  }
  ValidatedBeatorajaSkinModel model;
  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady &&
             !hasDiagnostic(result, "skin.renderer.projection.limit"),
         "large valid projection does not hit an app-specific frame limit");
}

void testBindingAndDisabledLookupsStayLogarithmicAtModelLimits() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.integerResult = {.value = 0, .supported = true};
  ValidatedBeatorajaSkinModel model;
  constexpr std::size_t bindingCount = 8'192;
  constexpr std::size_t destinationCount = 2'048;
  model.model.integerProperties.reserve(bindingCount);
  for (std::size_t index = 0; index < bindingCount; ++index) {
    model.model.integerProperties.push_back(
        {.id = SkinIntegerPropertyId{static_cast<std::uint32_t>(index + 1)},
         .domain = SkinIntegerPropertyDomain::ImageIndex,
         .source =
             SkinBuiltinPropertySelector{.value = static_cast<int>(index)},
         .authoredOrdinal = static_cast<std::uint32_t>(index + 1)});
    model.disabledOptionalObjects.push_back(
        static_cast<SkinObjectId>(20'000 + index));
  }
  auto object = imageObject(1, 1, true);
  std::get<SkinImageObject>(object.payload).stateIndex =
      SkinIntegerPropertyId{static_cast<std::uint32_t>(bindingCount)};
  model.model.objects.push_back(std::move(object));
  model.model.destinations.reserve(destinationCount);
  for (std::size_t index = 0; index < destinationCount; ++index) {
    model.model.destinations.push_back(
        destination(1, static_cast<std::uint32_t>(index + 1),
                    static_cast<double>(index % 100)));
  }

  resetSkinRendererLookupComparisonsForTesting();
  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady &&
             result.submitReady->commands.size() == destinationCount,
         "model-limit lookup fixture evaluates every destination");
  const auto comparisons = skinRendererLookupComparisonsForTesting();
  expect(comparisons > 0 && comparisons <= 70'000,
         "binding and disabled-object lookup work is logarithmically bounded");
}

void testDenseBindingLookupAndSparseObjectIds() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.integerResult = {.value = 0, .supported = true};
  ValidatedBeatorajaSkinModel model;
  for (std::uint32_t id = 1000; id < 9192; ++id) {
    model.model.integerProperties.push_back(
        {.id = SkinIntegerPropertyId{id},
         .domain = SkinIntegerPropertyDomain::ImageIndex,
         .source = SkinBuiltinPropertySelector{.value = 0}});
  }
  const auto maximum = std::numeric_limits<SkinObjectId>::max();
  for (SkinObjectId id : {maximum, SkinObjectId{7}, SkinObjectId{5}}) {
    auto object = imageObject(id, 1, true);
    std::get<SkinImageObject>(object.payload).stateIndex = SkinIntegerPropertyId{9191};
    model.model.objects.push_back(std::move(object));
    model.model.destinations.push_back(destination(id,
        static_cast<std::uint32_t>(model.model.destinations.size() + 1), 10.0));
  }
  resetSkinRendererLookupComparisonsForTesting();
  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3 &&
             result.submitReady->commands[0].sourceObject == maximum &&
             result.submitReady->commands[1].sourceObject == 7 &&
             result.submitReady->commands[2].sourceObject == 5,
         "unsorted sparse object IDs retain authored draw order and maximum ID");
  const auto comparisons = skinRendererLookupComparisonsForTesting();
  expect(comparisons > 0 && comparisons <= 3,
         "dense binding IDs require at most one comparison per destination");

  model.model.integerProperties[0].id = SkinIntegerPropertyId{0};
  model.model.integerProperties[1].id = SkinIntegerPropertyId{maximum};
  for (auto &object : model.model.objects) {
    std::get<SkinImageObject>(object.payload).stateIndex = SkinIntegerPropertyId{maximum};
  }
  const auto sparse = evaluate(renderer, runtime, model, resources, state, 2);
  expect(sparse.submitReady && sparse.submitReady->commands.size() == 3,
         "sparse binding IDs use the fallback search, including maximum ID");
  model.model.destinations[0].object = 6;
  const auto missing = evaluate(renderer, runtime, model, resources, state, 3);
  expect(!missing.submitReady &&
             hasDiagnostic(missing, "skin.renderer.model.destination_object"),
         "a hole in object IDs never resolves to the neighboring object");
  model.model.destinations[0].object = maximum;
  model.model.integerProperties.push_back(model.model.integerProperties.back());
  const auto duplicateBinding = evaluate(renderer, runtime, model, resources, state, 4);
  expect(!duplicateBinding.submitReady &&
             hasDiagnostic(duplicateBinding, "skin.renderer.model.binding_id"),
         "standalone model edits rebuild indexes and reject duplicate bindings");
  model.model.integerProperties.pop_back();
  model.model.objects.push_back(model.model.objects.back());
  const auto duplicateObject = evaluate(renderer, runtime, model, resources, state, 5);
  expect(!duplicateObject.submitReady &&
             hasDiagnostic(duplicateObject, "skin.renderer.model.object_id"),
         "standalone model reallocation retains duplicate-object validation");
  model.model.objects.pop_back();
  const auto recovered = evaluate(renderer, runtime, model, resources, state, 6);
  expect(recovered.submitReady && recovered.submitReady->commands.size() == 3,
         "standalone model corrections recover without stale validation state");
}

void testImageCommandsPreserveOrderAndBatchOnlyAdjacentCompatibility() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  resources.addImage(2, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {imageObject(1, 1, true), imageObject(2, 1, true),
                         imageObject(3, 2, true), imageObject(4, 1, true)};
  model.model.destinations = {
      destination(1, 10, 10.0), destination(2, 20, 60.0),
      destination(3, 30, 110.0), destination(4, 40, 160.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 4,
         "all valid image destinations lower to commands");
  if (!result.submitReady || result.submitReady->commands.size() != 4) {
    return;
  }
  expect(result.submitReady->commands[0].authoredOrdinal == 10 &&
             result.submitReady->commands[1].authoredOrdinal == 20 &&
             result.submitReady->commands[2].authoredOrdinal == 30 &&
             result.submitReady->commands[3].authoredOrdinal == 40,
         "command order is exactly authored destination order");
  expect(result.submitReady->adjacentBatches.size() == 3 &&
             result.submitReady->adjacentBatches[0].firstCommand == 0 &&
             result.submitReady->adjacentBatches[0].commandCount == 2 &&
             result.submitReady->adjacentBatches[1].firstCommand == 2 &&
             result.submitReady->adjacentBatches[1].commandCount == 1 &&
             result.submitReady->adjacentBatches[2].firstCommand == 3 &&
             result.submitReady->adjacentBatches[2].commandCount == 1,
         "only contiguous compatible image commands share a batch");
}

void testNumberUsesSignedGlyphSetPaddingAndNegativeAlignmentShift() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const auto regions = glyphRegions(12);
  resources.addImageAtlas(1, regions, 120, 20);
  resources.addImageAtlas(2, regions, 120, 20);
  FakeState state;
  state.integerResult = {.value = -42, .supported = true};

  SkinNumberObject number;
  number.digits.positive = glyphSprite(1, regions);
  number.digits.negative = glyphSprite(2, regions);
  number.digits.glyphsPerAnimationFrame = 12;
  number.value = SkinIntegerPropertyId{1};
  number.digitCount = 4;
  number.spacing = 2;
  number.alignment = 1;
  number.perDigitOffsets.resize(4);
  number.perDigitOffsets[2] = {.x = 1.0, .y = 2.0, .width = 3.0, .height = 4.0};

  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = number.value,
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = SkinBuiltinPropertySelector{.value = 71},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "signed-number",
                                 .payload = std::move(number),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 10, 100.0);
  presented.presentation.frames.front().width = 10.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "signed number emits sign and two value glyphs");
  if (!result.submitReady || result.submitReady->commands.size() != 3) {
    return;
  }
  const auto &sign = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &four = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  const auto &two = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[2].payload);
  expect(sign.resource == 2 && sign.vertices[0].u == 110.0F / 120.0F,
         "negative value selects the negative glyph set and sign glyph 11");
  expect(sign.vertices[0].x == 100.0F && four.vertices[0].x == 113.0F &&
             two.vertices[0].x == 124.0F,
         "number omits one slot, shifts left, then applies per-digit x");
  expect(four.vertices[0].y == 698.0F &&
             four.vertices[2].x - four.vertices[0].x == 13.0F &&
             four.vertices[2].y - four.vertices[0].y == -24.0F,
         "number per-digit y/width/height offsets remain authored geometry");
  expect(four.vertices[0].u == 40.0F / 120.0F &&
             two.vertices[0].u == 20.0F / 120.0F,
         "number digit values select exact normalized atlas regions");
}

void testFloatTruncatesAndUsesPositiveAlignmentShift() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const auto regions = glyphRegions(13);
  resources.addImageAtlas(3, regions, 130, 20);
  FakeState state;
  state.floatResult = {.value = 4.29, .supported = true};

  SkinFloatObject floating;
  floating.digits.positive = glyphSprite(3, regions);
  floating.digits.glyphsPerAnimationFrame = 13;
  floating.value = SkinFloatPropertyId{1};
  floating.integerDigits = 2;
  floating.fractionalDigits = 1;
  floating.spacing = 2;
  floating.alignment = 1;
  floating.signVisible = true;

  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = floating.value,
       .domain = SkinFloatPropertyDomain::FloatValue,
       .source = SkinBuiltinPropertySelector{.value = 72},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "float-number",
                                 .payload = std::move(floating),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 10, 50.0);
  presented.presentation.frames.front().width = 10.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 4,
         "float emits sign, integer, decimal point, and truncated fraction");
  if (!result.submitReady || result.submitReady->commands.size() != 4) {
    return;
  }
  const std::array<float, 4> expectedU = {120.0F / 130.0F, 40.0F / 130.0F,
                                          110.0F / 130.0F, 20.0F / 130.0F};
  for (std::size_t index = 0; index < expectedU.size(); ++index) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[index].payload);
    expect(quad.vertices[0].u == expectedU[index],
           "float glyph order matches FloatFormatter");
    expect(quad.vertices[0].x == 62.0F + 12.0F * index,
           "float applies the pinned positive omitted-slot shift");
  }
}

void testZeroCycleNumericSpriteDoesNotConsultItsTimer() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  auto regions = glyphRegions(12, 0);
  auto secondRow = glyphRegions(12, 1);
  regions.insert(regions.end(), secondRow.begin(), secondRow.end());
  resources.addImageAtlas(4, regions, 120, 40);
  FakeState state;
  state.integerResult = {.value = 7, .supported = true};
  state.timerResult = INT64_MIN;

  SkinNumberObject number;
  number.digits.positive = glyphSprite(4, regions, 0);
  number.digits.positive.timer = SkinTimerPropertyId{1};
  number.digits.glyphsPerAnimationFrame = 12;
  number.value = SkinIntegerPropertyId{1};
  number.digitCount = 1;
  auto timedNumber = number;
  timedNumber.digits.positive.cycleMillis = 100;
  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = number.value,
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = SkinBuiltinPropertySelector{.value = 74},
       .authoredOrdinal = 1});
  model.model.timerProperties.push_back(
      {.id = SkinTimerPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 75},
       .authoredOrdinal = 2});
  model.model.objects = {{.id = 1,
                          .authoredName = "zero-cycle-number",
                          .payload = std::move(number),
                          .authoredOrdinal = 1,
                          .critical = true},
                         {.id = 2,
                          .authoredName = "off-timer-number",
                          .payload = std::move(timedNumber),
                          .authoredOrdinal = 2,
                          .critical = true}};
  auto presented = destination(1, 10, 10.0);
  presented.presentation.frames.front().width = 10.0;
  presented.presentation.frames.front().height = 20.0;
  auto timedPresentation = destination(2, 20, 30.0);
  timedPresentation.presentation.frames.front().width = 10.0;
  timedPresentation.presentation.frames.front().height = 20.0;
  model.model.destinations = {std::move(presented),
                              std::move(timedPresentation)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 2,
         "zero-cycle and off-timer numeric sprites render row zero");
  expect(state.timerCalls == 1,
         "zero cycle skips its timer while nonzero cycle reads it once");
  if (result.submitReady && !result.submitReady->commands.empty()) {
    for (const auto &command : result.submitReady->commands) {
      const auto &quad = std::get<SkinTexturedQuadCommand>(command.payload);
      expect(quad.vertices[0].v == 0.5F,
             "zero-cycle and off-timer sprites both select row zero");
    }
  }
}

void testFalseDestinationSkipsNumericSourceTimerAfterValueLookup() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const auto regions = glyphRegions(12);
  resources.addImageAtlas(4, regions, 120, 20);
  FakeState state;

  SkinNumberObject number;
  number.digits.positive = glyphSprite(4, regions, 100);
  number.digits.positive.timer = SkinTimerPropertyId{1};
  number.digits.glyphsPerAnimationFrame = 12;
  number.value = SkinIntegerPropertyId{1};
  number.digitCount = 2;
  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = number.value,
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = runtime.numberCallback(),
       .authoredOrdinal = 1});
  model.model.booleanProperties.push_back({.id = SkinBooleanPropertyId{1},
                                           .source = runtime.falseCallback(),
                                           .authoredOrdinal = 2});
  model.model.timerProperties.push_back(
      {.id = SkinTimerPropertyId{1},
       .source = runtime.forbiddenTimerCallback(),
       .authoredOrdinal = 3});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "conditioned-number",
                                 .payload = std::move(number),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 10, 10.0);
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "false destination resolves numeric value but never its source timer");
}

void testLuaNumericStringsMatchPinnedParser() {
  const std::pair<std::string_view, int> cases[] = {
      {"12oops", 0}, {"\t12\t", 0}, {" 12 ", 12}, {"12.5", 12},
      {"0x-12", -18}, {"-0x12", 0}, {"+0x12", 0}, {"0x1p2", 0},
      {"1e2", 100}, {"1e2x", 0}, {"4294967297", 1}};
  for (const auto &[text, expected] : cases) {
    expect(luaJToInt(LuaScalar{std::string(text)}) == expected,
           "numeric callback strings use pinned LuaJ grammar and narrowing");
  }
}

void testLuaFractionalNumberUsesPinnedIntegerCoercion() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const auto regions = glyphRegions(10);
  resources.addImageAtlas(5, regions, 100, 20);
  FakeState state;

  SkinNumberObject number;
  number.digits.positive = glyphSprite(5, regions);
  number.digits.glyphsPerAnimationFrame = 10;
  number.value = SkinIntegerPropertyId{1};
  number.digitCount = 1;
  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = number.value,
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = runtime.fractionalNumberCallback(),
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "coerced-number",
                                 .payload = std::move(number),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 10, 10.0);
  presented.presentation.frames.front().width = 10.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(
      result.submitReady && result.submitReady->commands.size() == 1,
      "fractional Lua number coerces instead of failing its integer binding");
  if (result.submitReady && !result.submitReady->commands.empty()) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands.front().payload);
    expect(quad.vertices[0].u == 0.4F,
           "Lua integer coercion truncates toward zero like pinned toint");
  }
}

PreparedSkinTextAtlas avAtlas() {
  PreparedSkinTextAtlas atlas;
  atlas.id = 7;
  atlas.width = 100;
  atlas.height = 50;
  atlas.key.pointSize = 20;
  atlas.ascent = 16;
  atlas.capHeight = 15;
  atlas.descent = -4;
  atlas.lineHeight = 20;
  atlas.glyphs.emplace(U'A', SkinPreparedGlyphMetrics{
                                 .region = {.x = 10, .y = 5, .w = 10, .h = 20},
                                 .bearingX = 1,
                                 .bearingY = 15,
                                 .advance = 12,
                                 .layoutOffsetY = -20});
  atlas.glyphs.emplace(U'V', SkinPreparedGlyphMetrics{
                                 .region = {.x = 30, .y = 5, .w = 12, .h = 20},
                                 .bearingX = 2,
                                 .bearingY = 14,
                                 .advance = 13,
                                 .layoutOffsetY = -21});
  atlas.glyphs.emplace(U' ', SkinPreparedGlyphMetrics{
                                 .region = {.x = 50, .y = 5, .w = 4, .h = 20},
                                 .bearingX = 0,
                                 .bearingY = 15,
                                 .advance = 5,
                                 .layoutOffsetY = -20});
  atlas.kerning.emplace(std::pair{U'A', U'V'}, -2);
  return atlas;
}

PreparedSkinTextAtlas verticalAtlas() {
  PreparedSkinTextAtlas atlas;
  atlas.id = 8;
  atlas.width = 100;
  atlas.height = 100;
  atlas.key.pointSize = 20;
  atlas.ascent = 16;
  atlas.capHeight = 12;
  atlas.descent = -4;
  atlas.lineHeight = 20;
  atlas.glyphs.emplace(U'A', SkinPreparedGlyphMetrics{
                                 .region = {.x = 5, .y = 5, .w = 14, .h = 16},
                                 .bearingX = -1,
                                 .bearingY = 14,
                                 .advance = 13,
                                 .layoutOffsetY = -14});
  atlas.glyphs.emplace(U'g', SkinPreparedGlyphMetrics{
                                 .region = {.x = 25, .y = 5, .w = 13, .h = 20},
                                 .bearingX = -1,
                                 .bearingY = 10,
                                 .advance = 11,
                                 .layoutOffsetY = -22});
  atlas.glyphs.emplace(
      U'\u00c9',
      SkinPreparedGlyphMetrics{.region = {.x = 45, .y = 5, .w = 13, .h = 24},
                               .bearingX = -1,
                               .bearingY = 20,
                               .advance = 10,
                               .layoutOffsetY = -16});
  return atlas;
}

PreparedSkinTextAtlas bitmapAtlas(int type) {
  auto atlas = avAtlas();
  atlas.id = static_cast<SkinTextAtlasId>(70 + type);
  atlas.bitmapFont = true;
  atlas.bitmapFontType = type;
  atlas.layoutKind = SkinTextLayoutKind::Bitmap;
  atlas.originalSize = 20;
  atlas.pageWidth = 100;
  atlas.pageHeight = 50;
  return atlas;
}

PreparedSkinTextAtlas lr2ImageAtlas() {
  PreparedSkinTextAtlas atlas;
  atlas.id = 88;
  atlas.width = 16;
  atlas.height = 10;
  atlas.bitmapFont = true;
  atlas.bitmapFontType = 0;
  atlas.originalSize = 10;
  atlas.pageWidth = 16;
  atlas.pageHeight = 10;
  atlas.lineHeight = 10;
  atlas.capHeight = 10;
  atlas.layoutKind = SkinTextLayoutKind::Lr2Image;
  atlas.margin = 2;
  atlas.pages.push_back({.texture = {.idx = 880},
                         .width = 16,
                         .height = 10,
                         .bitmapFontType = 0,
                         .available = true});
  atlas.glyphs.emplace(
      U'A', SkinPreparedGlyphMetrics{.region = {.x = 0, .y = 0, .w = 4, .h = 8},
                                     .advance = 99,
                                     .page = 0,
                                     .bitmapFontType = 0});
  atlas.glyphs.emplace(
      U'B', SkinPreparedGlyphMetrics{.region = {.x = 4, .y = 0, .w = 6, .h = 8},
                                     .advance = 99,
                                     .page = 0,
                                     .bitmapFontType = 0});
  return atlas;
}

PreparedSkinTextAtlas practiceAsciiAtlas() {
  PreparedSkinTextAtlas atlas;
  atlas.id = 99;
  atlas.width = 16;
  atlas.height = 108;
  atlas.key.pointSize = 18;
  atlas.ascent = 14;
  atlas.capHeight = 13;
  atlas.descent = -4;
  atlas.lineHeight = 18;
  for (char32_t codepoint = 32; codepoint <= 126; ++codepoint) {
    const int ordinal = static_cast<int>(codepoint - 32);
    atlas.glyphs.emplace(
        codepoint,
        SkinPreparedGlyphMetrics{
            .region = {.x = ordinal % 16,
                       .y = (ordinal / 16) * 18,
                       .w = 1,
                       .h = 18},
            .bearingX = 0,
            .bearingY = 14,
            .advance = 1,
            .layoutOffsetY = -18});
  }
  return atlas;
}

std::string glyphRunText(const SkinDrawCommand &command) {
  const auto *run = std::get_if<SkinGlyphRunCommand>(&command.payload);
  if (run == nullptr) {
    return {};
  }
  std::string result;
  result.reserve(run->glyphs.size());
  for (const auto &glyph : run->glyphs) {
    if (glyph.codepoint > 0x7f) {
      return {};
    }
    result.push_back(static_cast<char>(glyph.codepoint));
  }
  return result;
}

void testPracticePositiveViewportStagesMutationAndDrawsNothing() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.practiceResult.supported = true;
  state.practiceResult.active = true;
  ValidatedBeatorajaSkinModel model;
  model.model.objects.push_back(
      {.id = 1,
       .authoredName = "practice",
       .payload = SkinPracticeObject{.visibleItems = 7},
       .authoredOrdinal = 1,
       .critical = true});
  auto presented = destination(1, 10, 80.0);
  presented.presentation.loop = 0;
  presented.presentation.frames.front() =
      {.timeMillis = 0, .x = 80.0, .y = 40.0, .width = 800.0, .height = 640.0};
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty() &&
             state.stagedPracticeVisibleItemCount == 7,
         "positive SkinPractice stages its retained viewport update and "
         "emits no draw command");

  model.model.booleanProperties.push_back(
      {.id = SkinBooleanPropertyId{1},
       .source = SkinBuiltinPropertySelector{1080}});
  model.model.destinations.front().presentation.conditions = {
      SkinBooleanPropertyId{1}};
  state.booleanResults[1080] = {.value = false, .supported = true};
  state.stagedPracticeVisibleItemCount.reset();
  const auto hidden = evaluate(renderer, runtime, model, resources, state, 2);
  expect(hidden.submitReady && state.booleanCalls == 1 &&
             state.stagedPracticeVisibleItemCount == 7,
         "positive Practice prepares runtime conditions before staging its "
         "viewport, including when hidden");

  state.stagedPracticeVisibleItemCount.reset();
  model.model.destinations.front().presentation.conditions = {9999};
  const auto disabled = evaluate(renderer, runtime, model, resources, state, 3);
  expect(disabled.submitReady && !state.stagedPracticeVisibleItemCount,
         "statically removed Practice does not change the viewport");

  model.model.destinations.front().presentation.conditions.clear();
  model.model.destinations.front().presentation.frames.clear();
  const auto empty = evaluate(renderer, runtime, model, resources, state, 4);
  expect(empty.submitReady && !state.stagedPracticeVisibleItemCount,
         "Practice with no destination frames is removed before preparation");
}

void testPracticeZeroRendersPinnedLegacyFallbackAndSelectedGraph() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, practiceAsciiAtlas());
  FakeState state;
  state.timerResults.emplace(41, 500'000);
  state.practiceResult.supported = true;
  state.practiceResult.active = true;
  state.practiceResult.mediaReady = true;
  state.practiceResult.horizontalInputMode = true;
  state.practiceResult.inputTurbo = true;
  state.practiceResult.keyMode = 24;
  state.practiceResult.cursorPosition = 1;
  state.practiceResult.items[0] =
      {.available = true, .label = "START TIME", .value = " 0:01.0"};
  state.practiceResult.items[1] =
      {.available = true, .label = "END TIME", .value = " 0:05.0"};
  state.practiceResult.graphType = 2;
  state.practiceResult.startTimeMillis = 1'000;
  state.practiceResult.endTimeMillis = 5'000;
  state.practiceResult.frequencyPercent = 150;
  for (std::size_t index = 0; index < state.practiceResult.judgeCounts.size();
       ++index) {
    state.practiceResult.judgeCounts[index] =
        {.fast = static_cast<std::int64_t>(index + 1),
         .slow = static_cast<std::int64_t>((index + 1) * 10)};
  }
  std::array<SkinEarlyLateDistribution, 10> buckets{};
  buckets[0][0] = 1;
  state.graphResult.earlyLateDistribution = buckets;

  ValidatedBeatorajaSkinModel model;
  model.model.objects.push_back(
      {.id = 1,
       .authoredName = "practice",
       .payload = SkinPracticeObject{.visibleItems = 0},
       .authoredOrdinal = 1,
       .critical = true});
  auto presented = destination(1, 10, 80.0);
  presented.presentation.loop = 0;
  presented.presentation.frames.front() =
      {.timeMillis = 0, .x = 80.0, .y = 40.0, .width = 800.0, .height = 640.0};
  model.model.destinations.push_back(std::move(presented));

  const auto result =
      evaluate(renderer, runtime, model, resources, state, 1, 2'000'000);
  expect(result.submitReady.has_value() && result.diagnostics.empty(),
         "zero-item SkinPractice evaluates from prepared glyphs and captured "
         "practice state");
  if (!result.submitReady) {
    return;
  }
  std::vector<std::string> text;
  std::vector<const SkinGlyphRunCommand *> runs;
  const SkinGeneratedTexturedQuadCommand *graphBackground = nullptr;
  std::size_t generated = 0;
  for (const auto &command : result.submitReady->commands) {
    if (const auto *run = std::get_if<SkinGlyphRunCommand>(&command.payload)) {
      text.push_back(glyphRunText(command));
      runs.push_back(run);
    } else if (std::holds_alternative<SkinGeneratedTexturedQuadCommand>(
                   command.payload)) {
      ++generated;
      if (graphBackground == nullptr) {
        graphBackground =
            &std::get<SkinGeneratedTexturedQuadCommand>(command.payload);
      }
    }
  }
  const std::vector<std::string> expected{
      "START TIME", " 0:01.0", "END TIME", " 0:05.0",
      "KEYS: F#1/A#1=UP, G1/A1=DOWN, F1=LEFT,",
      "B1=RIGHT, D#1/G#1=TURBO. PRESS C1 TO PLAY",
      "PGREAT : 11 1 10", "GREAT  : 22 2 20", "GOOD   : 33 3 30",
      "BAD    : 44 4 40", "POOR   : 55 5 50", "KPOOR  : 66 6 60"};
  expect(text == expected,
         "legacy fallback keeps exact source labels, values, 24K help/play "
         "text, and total-fast-slow judge rows");
  expect(runs.size() == expected.size() && !runs[0]->glyphs.empty() &&
             !runs[2]->glyphs.empty() &&
             runs[0]->glyphs.front().vertices.front().rgba == 0xff7f7f7fU &&
             runs[2]->glyphs.front().vertices.front().rgba == 0xff007fffU,
         "legacy fallback uses horizontal gray for unfocused rows and turbo "
         "orange for the focused row");
  expect(runs.size() == expected.size() &&
             runs[0]->glyphs.front().vertices.front().x == 180.0F &&
             runs[0]->glyphs.front().vertices.front().y == 138.0F &&
             runs[1]->glyphs.front().vertices.front().x == 330.0F &&
             runs[2]->glyphs.front().vertices.front().y == 160.0F &&
             runs[6]->glyphs.front().vertices.front().x == 430.0F,
         "legacy text uses the exact region eighth, value/judge offsets, "
         "seven-eighths origin, and twenty-two-pixel row spacing");
  expect(generated == 3,
         "legacy fallback selects exactly the early/late note graph in the "
         "bottom quarter of the practice destination");
  expect(graphBackground != nullptr &&
             graphBackground->vertices[0].x == 80.0F &&
             graphBackground->vertices[0].y == 520.0F &&
             graphBackground->vertices[2].x == 880.0F &&
             graphBackground->vertices[2].y == 680.0F,
         "legacy note graph occupies the exact bottom quarter of the BGA "
         "destination region");
  expect(!state.stagedPracticeVisibleItemCount.has_value(),
         "legacy fallback does not mutate the retained modern viewport");

  state.practiceResult.startTimeMillis = -1;
  state.practiceResult.endTimeMillis = -1;
  state.practiceResult.frequencyPercent = 0;
  const auto unscaled =
      evaluate(renderer, runtime, model, resources, state, 2, 2'100'000);
  const SkinGeneratedTexturedQuadCommand *cursor = nullptr;
  if (unscaled.submitReady) {
    for (const auto &command : unscaled.submitReady->commands) {
      const auto *texture =
          std::get_if<SkinGeneratedTexturedQuadCommand>(&command.payload);
      if (texture && texture->key.layer == SkinGeneratedTextureLayer::Cursor)
        cursor = texture;
    }
  }
  expect(cursor && cursor->texture.rgba &&
             (*cursor->texture.rgba)[3] == 0 &&
             (*cursor->texture.rgba)[8 * 4 + 3] == 255,
         "legacy graph omits negative range markers and leaves the play cursor "
         "unscaled for nonpositive frequency");
}

void testLegacyPracticeDistinguishesPopnFiveKeyHelp() {
  RuntimeHarness runtime;
  FakeResources resources;
  resources.addTextAtlas(1, practiceAsciiAtlas());
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .payload = SkinPracticeObject{.visibleItems = 0},
                          .critical = true}};
  auto presented = destination(1, 1, 0.0);
  presented.presentation.loop = 0;
  model.model.destinations.push_back(presented);
  for (const bool fiveKeys : {false, true}) {
    Skin2DRenderer renderer;
    FakeState state;
    state.practiceResult.supported = true;
    state.practiceResult.practiceMode = true;
    state.practiceResult.active = true;
    state.practiceResult.keyMode = 9;
    state.practiceResult.popnFiveKeys = fiveKeys;
    const auto frame = evaluate(renderer, runtime, model, resources, state, fiveKeys ? 2 : 1,
                                 1'000'000);
    bool foundHelp = false;
    const std::string expected = fiveKeys
        ? "KEYS: SCR=UP/DOWN, 2+SCR=LEFT/RIGHT, 4=TURBO"
        : "KEYS: 2/8=UP, 3/7=DOWN, 4=LEFT, 6=RIGHT,";
    if (frame.submitReady) {
      for (const auto &command : frame.submitReady->commands) {
        foundHelp = foundHelp || glyphRunText(command) == expected;
      }
    }
    expect(frame.submitReady && foundHelp,
           "POPN 5K uses normal key help while POPN 9K keeps its dedicated help");
  }
}

void testPracticeWithoutAuthoredObjectUsesBgaLegacyFallback() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, practiceAsciiAtlas());
  FakeState state;
  state.practiceResult.supported = true;
  state.practiceResult.practiceMode = true;
  state.practiceResult.items[0] =
      {.available = true, .label = "START TIME", .value = " 0:00.0"};
  std::array<SkinNormalDistribution, 10> buckets{};
  buckets[0][0] = 1;
  state.graphResult.normalDistribution = buckets;

  ValidatedBeatorajaSkinModel model;
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "bga",
                                 .payload = SkinBgaObject{},
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 10, 80.0);
  presented.presentation.loop = 0;
  presented.presentation.frames.front() =
      {.timeMillis = 0, .x = 80.0, .y = 40.0, .width = 800.0, .height = 640.0};
  model.model.destinations.push_back(std::move(presented));

  const auto result =
      evaluate(renderer, runtime, model, resources, state, 1, 1'000'000);
  bool hasStartLabel = false;
  bool hasBga = false;
  if (result.submitReady) {
    for (const auto &command : result.submitReady->commands) {
      hasStartLabel = hasStartLabel || glyphRunText(command) == "START TIME";
      hasBga = hasBga || std::holds_alternative<SkinBgaCommand>(command.payload);
    }
  }
  expect(result.submitReady && result.diagnostics.empty() && hasStartLabel &&
             !hasBga,
         "practice mode without an authored Practice object renders the "
         "legacy fallback in the BGA destination instead of BGA media");

  // Litone12 has a setup-only BGA and a playback BGA requiring chart media.
  model.model.booleanProperties = {
      {.id = SkinBooleanPropertyId{1},
       .source = SkinBuiltinPropertySelector{1080}},
      {.id = SkinBooleanPropertyId{2},
       .source = SkinBuiltinPropertySelector{-1080}},
      {.id = SkinBooleanPropertyId{3},
       .source = SkinBuiltinPropertySelector{171}}};
  model.model.destinations.front().presentation.conditions = {
      SkinBooleanPropertyId{1}};
  auto playback = model.model.destinations.front();
  playback.presentation.authoredOrdinal = 11;
  playback.presentation.conditions = {SkinBooleanPropertyId{2},
                                       SkinBooleanPropertyId{3}};
  model.model.destinations.push_back(playback);
  const auto labelCount = [&](std::uint64_t serial) {
    const auto frame = evaluate(renderer, runtime, model, resources, state,
                                serial, 1'000'000);
    expect(frame.submitReady && frame.diagnostics.empty(),
           "conditional practice BGA frame evaluates successfully");
    std::size_t count = 0;
    if (frame.submitReady) {
      for (const auto &command : frame.submitReady->commands) {
        if (glyphRunText(command) == "START TIME") ++count;
      }
    }
    return count;
  };
  state.practiceResult.active = true;
  state.booleanResults = {{1080, {.value = true, .supported = true}},
                           {-1080, {.value = false, .supported = true}},
                           {171, {.value = false, .supported = true}}};
  expect(labelCount(2) == 1, "no-BGA chart shows one practice setup panel");
  state.practiceResult.active = false;
  state.booleanResults[1080].value = false;
  state.booleanResults[-1080].value = true;
  expect(labelCount(3) == 1,
         "no-BGA chart retains the practice panel after section startup");
  state.booleanResults[171].value = true;
  expect(labelCount(4) == 1,
         "a visible playback BGA does not duplicate the practice panel");
  state.booleanResults[171].value = false;
  model.model.destinations.front().presentation.conditions.push_back(9999);
  expect(labelCount(5) == 0,
         "practice fallback respects other skin visibility conditions");
  model.model.destinations.front().presentation.conditions.pop_back();
  state.practiceResult.practiceMode = false;
  expect(labelCount(6) == 0,
         "ordinary gameplay never resurrects the practice panel");
}

void testLegacyPracticeCachesEachGraphTypeIndependently() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.practiceResult.supported = true;
  state.practiceResult.practiceMode = true;
  std::array<SkinNormalDistribution, 10> normal{};
  std::array<SkinJudgeDistribution, 10> judge{};
  normal[0][0] = 1;
  judge[0][1] = 1;
  state.graphResult.normalDistribution = normal;
  state.graphResult.judgementDistribution = judge;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1, .payload = SkinBgaObject{},
                          .critical = true}};
  auto presented = destination(1, 1, 0.0);
  presented.presentation.loop = 0;
  model.model.destinations.push_back(presented);
  const auto first = evaluate(renderer, runtime, model, resources, state, 1,
                              1'000'000);
  const auto steady = evaluate(renderer, runtime, model, resources, state, 2,
                               1'016'000);
  const auto cached = renderer.generatedTextureCacheStatsForTesting();
  expect(first.submitReady && steady.submitReady &&
             cached.rasterizations == 3 && cached.reuses == 3,
         "legacy Practice retains its graph textures between source update ticks");
  state.practiceResult.graphType = 1;
  const auto changed = evaluate(renderer, runtime, model, resources, state, 3,
                                1'020'000);
  const auto shape = [](const SkinFrameEvaluationResult &frame) {
    const SkinGeneratedTexturedQuadCommand *result = nullptr;
    if (frame.submitReady) {
      for (const auto &command : frame.submitReady->commands) {
        const auto *texture =
            std::get_if<SkinGeneratedTexturedQuadCommand>(&command.payload);
        if (texture && texture->key.layer == SkinGeneratedTextureLayer::Shape)
          result = texture;
      }
    }
    return result;
  };
  const auto *normalShape = shape(first);
  const auto *judgeShape = shape(changed);
  expect(normalShape && judgeShape && normalShape->key != judgeShape->key &&
             *normalShape->texture.rgba != *judgeShape->texture.rgba,
         "changing legacy graph type immediately selects an independent texture");
  state.practiceResult.graphType = 0;
  const auto restored = evaluate(renderer, runtime, model, resources, state, 4,
                                 1'030'000);
  const auto *restoredShape = shape(restored);
  expect(normalShape && restoredShape &&
             normalShape->key == restoredShape->key &&
             normalShape->texture.rgba == restoredShape->texture.rgba,
         "returning to the normal graph reuses its retained texture");
}

void testAuthoredPracticeSuppressesBgaThroughoutPracticeMode() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.practiceResult.supported = true;
  state.practiceResult.practiceMode = true;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {
      {.id = 1, .payload = SkinBgaObject{}, .critical = true},
      {.id = 2, .payload = SkinPracticeObject{.visibleItems = 10},
       .critical = true}};
  model.model.destinations.push_back(destination(1, 1, 0.0));
  // PlaySkin retains its Practice reference even when the object is hidden
  // or removed for an empty destination.
  auto hiddenPractice = destination(2, 2, 0.0);
  hiddenPractice.presentation.frames.clear();
  model.model.destinations.push_back(hiddenPractice);
  for (const bool active : {true, false}) {
    state.practiceResult.active = active;
    const auto frame = evaluate(renderer, runtime, model, resources, state,
                                active ? 1 : 2);
    expect(frame.submitReady && frame.submitReady->commands.empty() &&
               frame.diagnostics.empty(),
           "authored Practice suppresses both BGA media and legacy fallback "
           "in setup and playback");
  }
  state.practiceResult.practiceMode = false;
  const auto ordinary = evaluate(renderer, runtime, model, resources, state, 3);
  expect(ordinary.submitReady && ordinary.submitReady->commands.size() == 1 &&
             std::holds_alternative<SkinBgaCommand>(
                 ordinary.submitReady->commands.front().payload),
         "an authored Practice does not suppress ordinary gameplay BGA");
}

SkinObjectDefinition textObject(SkinObjectId id, bool critical,
                                SkinStringPropertyId value = {}) {
  SkinTextObject text;
  text.font = 90;
  text.pointSize = 20;
  text.alignment = 0;
  if (value) {
    text.value = value;
  } else {
    text.literal = "AV";
  }
  return {.id = id,
          .authoredName = "text-" + std::to_string(id),
          .payload = std::move(text),
          .authoredOrdinal = id,
          .critical = critical};
}

// Opt-in CPU frame-evaluation benchmark; no GPU, file I/O, or Lua callbacks.
// Run the same binary/build flags before and after a text optimization.
int benchmarkTextFrames() {
  FakeResources resources;
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  BeatorajaSkinConfiguration configuration;
  auto atlas = avAtlas();
  atlas.glyphs.emplace(U'한', atlas.glyphs.at(U'A'));
  atlas.glyphs.emplace(U'😀', atlas.glyphs.at(U'V'));
  for (SkinObjectId id = 1; id <= 32; ++id) {
    resources.addTextAtlas(id, atlas);
    auto object = textObject(id, true);
    auto &text = std::get<SkinTextObject>(object.payload);
    text.literal = std::string(id + 12, 'A');
    for (int repeat = 0; repeat < 12; ++repeat) text.literal += "AV한😀";
    model.model.objects.push_back(std::move(object));
    model.model.destinations.push_back(destination(id, id, 10.0));
  }
  const auto playViewport = viewport();
  for (const bool changing : {false, true}) {
    Skin2DRenderer renderer;
    std::size_t glyphs = 0;
    constexpr std::uint64_t warmup = 100;
    constexpr std::uint64_t frames = 2000;
    std::chrono::steady_clock::time_point start;
    for (std::uint64_t frame = 1; frame <= warmup + frames; ++frame) {
      if (frame == warmup + 1) start = std::chrono::steady_clock::now();
      if (changing) {
        for (auto &object : model.model.objects) {
          auto &value = std::get<SkinTextObject>(object.payload).literal;
          // Unique values exercise sustained misses and bounded-cache eviction.
          for (int bit = 0; bit < 12; ++bit) {
            value[bit] = (frame & (1U << bit)) ? 'A' : 'V';
          }
        }
      }
      state.capturedSerial = frame;
      const auto result = renderer.evaluateFrame(
          {.frameSerial = frame, .sessionSerial = 1, .model = model,
           .configuration = configuration, .resources = resources,
           .viewport = playViewport, .state = state});
      if (!result.submitReady || result.submitReady->commands.size() != 32) {
        std::cerr << "text benchmark frame failed\n";
        return 1;
      }
      if (frame > warmup) {
        for (const auto &command : result.submitReady->commands) {
          glyphs += std::get<SkinGlyphRunCommand>(command.payload).glyphs.size();
        }
      }
    }
    const auto micros = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - start).count() / frames;
    std::cout << "text_frames " << (changing ? "changing" : "stable")
              << " us/frame=" << micros << " glyphs=" << glyphs << '\n';
  }
  return 0;
}

void testRepeatedTextKeepsValuesAtlasChecksAndLineBreaksCurrent() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeState state;
  FakeResources resources;
  auto atlas = avAtlas();
  atlas.glyphs.emplace(U'한', atlas.glyphs.at(U'A'));
  atlas.glyphs.emplace(U'😀', atlas.glyphs.at(U'V'));
  resources.addTextAtlas(1, atlas);
  ValidatedBeatorajaSkinModel model;
  model.model.objects.push_back(textObject(1, true));
  model.model.destinations.push_back(destination(1, 10, 10.0));
  auto &value = std::get<SkinTextObject>(model.model.objects[0].payload).literal;
  value = "A한\r\n😀V";
  for (std::uint64_t frame = 1; frame <= 2; ++frame) {
    const auto result = evaluate(renderer, runtime, model, resources, state, frame);
    expect(result.submitReady && result.submitReady->commands.size() == 1,
           "multilingual text renders on both initial and repeated frames");
    if (result.submitReady && result.submitReady->commands.size() == 1) {
      const auto &glyphs = std::get<SkinGlyphRunCommand>(
          result.submitReady->commands[0].payload).glyphs;
      expect(glyphs.size() == 4 && glyphs[0].codepoint == U'A' &&
                 glyphs[1].codepoint == U'한' && glyphs[2].codepoint == U'😀' &&
                 glyphs[3].codepoint == U'V' &&
                 glyphs[2].vertices[0].y > glyphs[0].vertices[0].y,
             "cached text preserves Unicode scalars and CRLF line layout");
    }
  }
  value = "V";
  const auto changed = evaluate(renderer, runtime, model, resources, state, 3);
  expect(changed.submitReady && changed.submitReady->commands.size() == 1 &&
             glyphRunText(changed.submitReady->commands[0]) == "V",
         "changing a text value replaces the previous frame's decoded value");

  // Same atlas ID with new contents: cached scalars must not retain glyphs.
  FakeResources missingResources;
  auto missingAtlas = atlas;
  missingAtlas.glyphs.erase(U'V');
  missingResources.addTextAtlas(1, missingAtlas);
  const auto missing = evaluate(renderer, runtime, model, missingResources, state, 4);
  expect(!missing.submitReady && hasDiagnostic(missing, "skin.renderer.text.glyph"),
         "a warmed text value still checks the current atlas for missing glyphs");
  const auto restored = evaluate(renderer, runtime, model, resources, state, 5);
  expect(restored.submitReady && restored.submitReady->commands.size() == 1,
         "restoring a missing atlas glyph makes warmed text visible again");

  value = "AV";
  auto bitmap = bitmapAtlas(0);
  bitmap.glyphs.erase(U'V');
  FakeResources bitmapResources;
  bitmapResources.addTextAtlas(1, bitmap);
  const auto filtered = evaluate(renderer, runtime, model, bitmapResources, state, 6);
  expect(filtered.submitReady && filtered.submitReady->commands.size() == 1 &&
             glyphRunText(filtered.submitReady->commands[0]) == "A",
         "bitmap text still omits unavailable glyphs");
  const auto unfiltered = evaluate(renderer, runtime, model, resources, state, 7);
  expect(unfiltered.submitReady && unfiltered.submitReady->commands.size() == 1 &&
             glyphRunText(unfiltered.submitReady->commands[0]) == "AV",
         "filtering one atlas does not poison cached text for another atlas");

  value = "A\xed\xa0\x80";
  const auto malformed = evaluate(renderer, runtime, model, resources, state, 8);
  expect(!malformed.submitReady && hasDiagnostic(malformed, "skin.renderer.text.utf8"),
         "a malformed dynamic value never reuses a previous valid text run");
  value = "Z\xed\xa0\x80";
  const auto ordered = evaluate(renderer, runtime, model, resources, state, 9);
  expect(!ordered.submitReady && hasDiagnostic(ordered, "skin.renderer.text.glyph"),
         "missing glyph before malformed bytes retains scalar diagnostic precedence");
}

void testLuaFloatFormattingAcrossArithmeticBoundaries() {
  // Float.toString(Float.intBitsToFloat(bits)), Java 8: subnormal/normal,
  // 32-/64-bit arithmetic boundaries, exact powers of two, and maximum float.
  const std::pair<std::uint32_t, std::string_view> cases[] = {
      {0x00000001U, "1.4E-45"},
      {0x00000002U, "2.8E-45"},
      {0x007fffffU, "1.1754942E-38"},
      {0x00800000U, "1.17549435E-38"},
      {0x00800001U, "1.1754945E-38"},
      {0x2f7fffffU, "2.3283063E-10"},
      {0x2f800000U, "2.3283064E-10"},
      {0x2f800001U, "2.3283067E-10"},
      {0x3dcccccdU, "0.1"},
      {0x4c000001U, "3.3554436E7"},
      {0x5e800000U, "4.611686E18"},
      {0x5f000000U, "9.223372E18"},
      {0x68ffffffU, "9.671406E24"},
      {0x69000000U, "9.6714065E24"},
      {0x69000001U, "9.671408E24"},
      {0x7f7fffffU, "3.4028235E38"},
  };
  for (const auto &[bits, expected] : cases) {
    expect(luaJFloatString(std::bit_cast<float>(bits)) == expected,
           "portable float arithmetic preserves pinned Java boundary rounding");
    expect(luaJFloatString(std::bit_cast<float>(bits | 0x80000000U)) ==
               "-" + std::string(expected),
           "portable float arithmetic preserves negative boundary rounding");
  }
}

void testLuaNumericTextUsesPinnedFormatting() {
  const std::pair<std::string_view, std::string_view> cases[] = {
      {"1.5", "1.5"}, {"1.23456789", "1.2345679"},
      {"0.0001", "1.0E-4"}, {"0.001", "0.001"},
      {"9999999.5", "1.0E7"}, {"1e20", "1.0E20"},
      {"-0.0", "0"}, {"0/0", "nan"}, {"1/0", "inf"},
      {"-1/0", "-inf"}, {"1.401298464324817e-45", "1.4E-45"},
      {"1.1754943508222875e-38", "1.17549435E-38"},
      {"1e-50", "0.0"}, {"1e40", "Infinity"},
      {"2^83", "9.6714065E24"},
      {"9223372036854775808.0", "9223372036854775807"}};
  for (const auto &[expression, expected] : cases) {
    RuntimeHarness runtime(expression);
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addTextAtlas(1, practiceAsciiAtlas());
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    model.model.stringProperties.push_back(
        {.id = SkinStringPropertyId{1}, .source = runtime.parityCallback(),
         .authoredOrdinal = 1});
    model.model.objects.push_back(textObject(1, true, SkinStringPropertyId{1}));
    auto presented = destination(1, 10, 100.0);
    presented.presentation.frames.front().width = 300.0;
    presented.presentation.frames.front().height = 20.0;
    model.model.destinations.push_back(std::move(presented));
    const auto result = evaluate(
        renderer, runtime, model, resources, state, 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    const std::string actual = result.submitReady &&
                                     result.submitReady->commands.size() == 1
                                 ? glyphRunText(result.submitReady->commands[0])
                                 : "<no text>";
    expect(actual == expected,
           "numeric text callbacks preserve pinned LuaJ visible formatting");
    if (actual != expected) {
      std::cerr << expression << ": expected " << expected
                << ", got " << actual << '\n';
    }
  }
}

void testTextUsesPreparedMetricsKerningAndAtlasUvs() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, avAtlas());
  FakeState state;
  state.stringResult = {.value = "AV", .supported = true};
  ValidatedBeatorajaSkinModel model;
  model.model.stringProperties.push_back(
      {.id = SkinStringPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 73},
       .authoredOrdinal = 1});
  model.model.objects.push_back(textObject(1, true, SkinStringPropertyId{1}));
  auto presented = destination(1, 10, 100.0);
  presented.presentation.frames.front().width = 100.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "prepared text lowers to one glyph-run command");
  if (!result.submitReady || result.submitReady->commands.size() != 1 ||
      !std::holds_alternative<SkinGlyphRunCommand>(
          result.submitReady->commands[0].payload)) {
    return;
  }
  const auto &run =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[0].payload);
  expect(run.atlas == 7 && run.glyphs.size() == 2,
         "text command retains the prepared object atlas and both glyphs");
  if (run.glyphs.size() != 2) {
    return;
  }
  expect(run.glyphs[0].codepoint == U'A' &&
             run.glyphs[0].vertices[0].x == 100.0F &&
             run.glyphs[0].vertices[0].u == 0.1F &&
             run.glyphs[0].vertices[0].v == 0.5F,
         "first text glyph uses prepared bearing and nontrivial atlas UV");
  expect(run.glyphs[1].codepoint == U'V' &&
             run.glyphs[1].vertices[0].x == 111.0F,
         "AV placement consumes the prepared negative pair kerning");
}

void testScalableTextCombinesOnlyAvailableVariations() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  auto atlas = avAtlas();
  const auto variant = skinVariationKey(U'A', U'\ufe0f');
  atlas.glyphs.emplace(variant, atlas.glyphs.at(U'A'));
  atlas.glyphs.at(variant).advance = 24;
  resources.addTextAtlas(1, std::move(atlas));
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto text = textObject(1, true);
  std::get<SkinTextObject>(text.payload).literal = "AA\ufe0fA\ufe0e";
  model.model.objects.push_back(std::move(text));
  auto presented = destination(1, 10, 100.0);
  presented.presentation.frames.front().width = 100.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));
  const auto result = evaluate(renderer, runtime, model, resources, state);
  const auto *run = result.submitReady && result.submitReady->commands.size() == 1
      ? std::get_if<SkinGlyphRunCommand>(&result.submitReady->commands.front().payload)
      : nullptr;
  expect(run && run->glyphs.size() == 3 && run->glyphs[0].codepoint == U'A' &&
             run->glyphs[1].codepoint == variant && run->glyphs[2].codepoint == U'A' &&
             run->glyphs[2].vertices[0].x == 136.0F,
         "mixed text uses variant advance and falls back to base for an unavailable selector");
}

void testBitmapTextUsesPinnedScaleShadowAndDistanceFieldState() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, bitmapAtlas(0));
  resources.addTextAtlas(2, bitmapAtlas(1));
  resources.addTextAtlas(3, bitmapAtlas(2));
  FakeState state;
  ValidatedBeatorajaSkinModel model;

  auto ordinary = textObject(1, true);
  auto &ordinaryText = std::get<SkinTextObject>(ordinary.payload);
  ordinaryText.literal = "A";
  ordinaryText.pointSize = 10;
  ordinaryText.shadowRgba = {255, 255, 255, 255};
  ordinaryText.shadowOffsetX = 4.0;
  ordinaryText.shadowOffsetY = 2.0;
  auto distance = textObject(2, true);
  auto &distanceText = std::get<SkinTextObject>(distance.payload);
  distanceText.literal = "A";
  distanceText.pointSize = 10;
  distanceText.outlineRgba = {1, 2, 3, 4};
  distanceText.outlineWidth = 0.5;
  distanceText.shadowRgba = {5, 6, 7, 8};
  distanceText.shadowOffsetX = 4.0;
  distanceText.shadowOffsetY = 2.0;
  distanceText.shadowSmoothness = 0.4;
  auto colored = textObject(3, true);
  auto &coloredText = std::get<SkinTextObject>(colored.payload);
  coloredText.literal = "A";
  coloredText.pointSize = 10;
  model.model.objects = {std::move(ordinary), std::move(distance),
                         std::move(colored)};

  auto ordinaryDestination = destination(1, 10, 100.0);
  ordinaryDestination.presentation.frames.front().width = 100.0;
  ordinaryDestination.presentation.frames.front().height = 40.0;
  auto distanceDestination = destination(2, 20, 200.0);
  distanceDestination.presentation.frames.front().width = 100.0;
  distanceDestination.presentation.frames.front().height = 40.0;
  auto coloredDestination = destination(3, 30, 300.0);
  coloredDestination.presentation.frames.front().width = 100.0;
  coloredDestination.presentation.frames.front().height = 40.0;
  model.model.destinations = {std::move(ordinaryDestination),
                              std::move(distanceDestination),
                              std::move(coloredDestination)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "ordinary and both distance-field bitmap-font types lower from prepared resources");
  if (!result.submitReady || result.submitReady->commands.size() != 3) {
    return;
  }
  const auto &ordinaryRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[0].payload);
  const auto &distanceRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[1].payload);
  const auto &coloredRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[2].payload);
  expect(ordinaryRun.glyphs.size() == 2 &&
             ordinaryRun.glyphs[0].vertices[0].x == 104.0F &&
             ordinaryRun.glyphs[1].vertices[0].x == 100.0F &&
             ordinaryRun.glyphs[1].vertices[1].x -
                     ordinaryRun.glyphs[1].vertices[0].x ==
                 5.0F &&
             ordinaryRun.glyphs[0].vertices[0].rgba == 0xff7f7f7fU &&
             ordinaryRun.glyphs[1].vertices[0].rgba == 0xffffffffU &&
             ordinaryRun.state.filter == SkinFilterMode::Linear &&
             !ordinaryRun.state.distanceField,
         "ordinary bitmap text scales by text size over descriptor size and emits its half-tint shadow before the main glyph");
  expect(distanceRun.state.filter == SkinFilterMode::Linear &&
             distanceRun.state.distanceField &&
             !distanceRun.state.distanceField->colored &&
             distanceRun.state.distanceField->outlineDistance == 0.25 &&
             distanceRun.state.distanceField->outlineRgba ==
                 std::array<std::uint8_t, 4>{1, 2, 3, 4} &&
             distanceRun.state.distanceField->shadowRgba ==
                 std::array<std::uint8_t, 4>{5, 6, 7, 8} &&
             distanceRun.state.distanceField->shadowSmoothing == 0.2 &&
             distanceRun.state.distanceField->shadowOffsetU == 0.04 &&
             distanceRun.state.distanceField->shadowOffsetV == 0.04,
         "distance-field bitmap text carries pinned outline and normalized shadow uniforms in immutable draw state");
  expect(coloredRun.state.distanceField &&
             coloredRun.state.distanceField->colored,
         "colored distance-field bitmap text preserves its distinct source type in draw state");
}

void testDistanceFieldTextAddsStandardFallbackColorOverlay() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  auto atlas = bitmapAtlas(1);
  atlas.glyphs.at(U'A').bitmapFontType = 1;
  atlas.glyphs.at(U'V').bitmapFontType = 0;
  resources.addTextAtlas(1, std::move(atlas));
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto text = textObject(1, true);
  auto &definition = std::get<SkinTextObject>(text.payload);
  definition.literal = "AV";
  definition.pointSize = 20;
  model.model.objects.push_back(std::move(text));
  auto presented = destination(1, 10, 100.0);
  presented.presentation.frames.front().width = 100.0;
  presented.presentation.frames.front().height = 20.0;
  presented.presentation.frames.front().rgba = {64, 128, 191, 128};
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "mixed distance-field text lowers as one ordered glyph command");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &run = std::get<SkinGlyphRunCommand>(
      result.submitReady->commands.front().payload);
  expect(run.glyphs.size() == 2 && run.fallbackColorOverlays.size() == 1 &&
             run.fallbackColorOverlays.front().codepoint == U'V' &&
             run.fallbackColorOverlays.front().vertices.front().rgba ==
                 0x80ffffffU,
         "a standard fallback under a distance-field primary is redrawn "
         "bilinearly in white with the authored alpha");
}

void testLr2ImageTextUsesHeightMarginAlignmentShrinkAndMissingNoDraw() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, lr2ImageAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto text = textObject(1, true);
  auto &definition = std::get<SkinTextObject>(text.payload);
  definition.literal = "AXB";
  definition.pointSize = 0;
  definition.alignment = 2;
  definition.overflow = 0;
  definition.wrapping = true;
  model.model.objects.push_back(std::move(text));
  auto presented = destination(1, 10, 100.0);
  presented.presentation.frames.front().width = 12.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.diagnostics.empty() &&
             result.submitReady->commands.size() == 1,
         "LR2 image text skips an absent glyph without rejecting its atlas");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &run = std::get<SkinGlyphRunCommand>(
      result.submitReady->commands.front().payload);
  expect(run.glyphs.size() == 2 && run.glyphs[0].codepoint == U'A' &&
             run.glyphs[1].codepoint == U'B' &&
             run.glyphs[0].vertices[0].x == 88.0F &&
             run.glyphs[1].vertices[0].x == 93.0F &&
             run.glyphs[0].vertices[1].x -
                     run.glyphs[0].vertices[0].x ==
                 4.0F &&
             run.glyphs[1].vertices[1].x -
                     run.glyphs[1].vertices[0].x ==
                 6.0F &&
             std::abs(run.glyphs[0].vertices[3].y -
                      run.glyphs[0].vertices[0].y) == 20.0F,
         "LR2 layout scales from destination height, includes one scaled "
         "margin after each available glyph in measured right alignment, "
         "always shrinks the complete run to destination width, and does not "
         "require the unused point-size field");
}

void testTextVerticalPlacementMatchesPinnedBitmapFontBaseline() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, verticalAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto text = textObject(1, true);
  std::get<SkinTextObject>(text.payload).literal =
      std::string("Ag") + "\xc3\x89\nA";
  model.model.objects.push_back(std::move(text));
  auto presented = destination(1, 10, 100.0);
  presented.presentation.frames.front().y = 100.0;
  presented.presentation.frames.front().width = 100.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "cap, descender, and diacritic text lowers as one glyph run");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &run = std::get<SkinGlyphRunCommand>(
      result.submitReady->commands.front().payload);
  expect(run.glyphs.size() == 4,
         "vertical baseline fixture retains both hard lines");
  if (run.glyphs.size() != 4) {
    return;
  }
expect(run.glyphs[0].vertices[0].y == 614.0F,
         "cap glyph subtracts cap height from the destination-top baseline");
  expect(run.glyphs[1].vertices[0].y == 622.0F,
         "descender uses its taller prepared bitmap below the baseline");
  expect(run.glyphs[2].vertices[0].y == 616.0F,
         "diacritic bearing can extend above the cap-height line");
  expect(run.glyphs[3].vertices[0].y == 634.0F,
         "second hard line applies one prepared line-height step");
}

void testSelectorCompatibilitySkipsTransientlyMissingGlyphs() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(2, avAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto text = textObject(2, false);
  std::get<SkinTextObject>(text.payload).literal = "AZ";
  model.model.objects = {std::move(text)};
  model.model.destinations = {destination(2, 20, 60.0)};
  // BeatorajaCompatibility does not enforce LuaDecoderLimit, so a transiently
  // absent glyph (while the selector atlas patch builds) must render the
  // available glyphs instead of suppressing the whole run.
  const auto result = evaluate(
      renderer, runtime, model, resources, state, 1, 0, nullptr, std::nullopt,
      nullptr, 1, false, nullptr, nullptr, nullptr,
      skin::SkinSafetyPolicy(skin::SkinSafetyLevel::BeatorajaCompatibility));
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "selector text with a transiently missing glyph still lowers");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto *run = std::get_if<SkinGlyphRunCommand>(
      &result.submitReady->commands.front().payload);
  expect(run != nullptr && run->glyphs.size() == 1 &&
             run->glyphs[0].codepoint == U'A',
         "the available glyph renders and the transiently missing one is skipped");
}

void testMissingTextGlyphHonorsCriticalityWithoutPartialCommands() {
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
    resources.addTextAtlas(2, avAtlas());
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    auto missing = textObject(2, true);
    std::get<SkinTextObject>(missing.payload).literal = "AZ";
    model.model.objects = {imageObject(1, 1, true), std::move(missing)};
    model.model.destinations = {destination(1, 10, 10.0),
                                destination(2, 20, 60.0)};
    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(!result.submitReady &&
               hasDiagnostic(result, "skin.renderer.text.glyph"),
           "critical missing glyph discards commands emitted earlier");
  }
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
    resources.addTextAtlas(2, avAtlas());
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    auto missing = textObject(2, false);
    std::get<SkinTextObject>(missing.payload).literal = "AZ";
    model.model.objects = {imageObject(1, 1, true), std::move(missing)};
    model.model.destinations = {destination(1, 10, 10.0),
                                destination(2, 20, 60.0)};
    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady && result.submitReady->commands.size() == 1 &&
               result.submitReady->commands[0].sourceObject == 1,
           "optional missing glyph suppresses its whole text run only");
  }
}

void testFalseDestinationSkipsTextValueCallback() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.stringProperties.push_back({.id = SkinStringPropertyId{1},
                                          .source = runtime.failCallback(),
                                          .authoredOrdinal = 1});
  model.model.booleanProperties.push_back({.id = SkinBooleanPropertyId{1},
                                           .source = runtime.falseCallback(),
                                           .authoredOrdinal = 2});
  model.model.objects.push_back(textObject(1, true, SkinStringPropertyId{1}));
  auto presented = destination(1, 10, 10.0);
  presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "false text destination does not invoke its value callback");
}

void testCompatibilityHiddenTextStillUpdatesFollowingImage() {
  for (int hiddenBy = 0; hiddenBy < 6; ++hiddenBy) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(2, {.x = 0, .y = 0, .w = 10, .h = 10});
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    model.model.stringProperties.push_back(
        {.id = SkinStringPropertyId{1}, .source = runtime.textValueCallback()});
    model.model.booleanProperties = {
        {.id = SkinBooleanPropertyId{1}, .source = runtime.textHiddenCallback()},
        {.id = SkinBooleanPropertyId{2}, .source = runtime.textSeenCallback()}};
    model.model.timerProperties.push_back(
        {.id = SkinTimerPropertyId{1}, .source = SkinBuiltinPropertySelector{1}});
    model.model.objects = {textObject(1, true, SkinStringPropertyId{1}),
                           imageObject(2, 2, true)};
    auto hidden = destination(1, 10, 10.0);
    if (hiddenBy == 0) {
      hidden.presentation.drawCondition = SkinBooleanPropertyId{1};
    } else if (hiddenBy == 1) {
      hidden.presentation.timer = SkinTimerPropertyId{1};
    } else if (hiddenBy == 2) {
      hidden.presentation.frames.front().timeMillis = 100;
    } else if (hiddenBy == 3) {
      hidden.presentation.conditions = {999};
    } else if (hiddenBy == 4) {
      hidden.presentation.frames.clear();
    } else {
      hidden.presentation.mouseRect = {.x = 0, .y = 0, .width = 10, .height = 10};
    }
    auto following = destination(2, 20, 60.0);
    following.presentation.drawCondition = SkinBooleanPropertyId{2};
    model.model.destinations = {std::move(hidden), std::move(following)};
    const auto result = evaluate(
        renderer, runtime, model, resources, state, 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    if (hiddenBy < 3 || hiddenBy == 5) {
      expect(result.submitReady && result.submitReady->commands.size() == 1 &&
                 result.submitReady->commands.front().sourceObject == 2 &&
                 result.diagnostics.empty(),
             "runtime-hidden text resolves its value before the following "
             "image, without requiring a text atlas or emitting text");
    } else {
      expect(result.submitReady && result.submitReady->commands.empty(),
             "configured-option and empty-destination pruning skip text values");
    }
    if (hiddenBy == 0) {
      model.model.stringProperties.front().source = runtime.failCallback();
      model.model.destinations.back().presentation.drawCondition.reset();
      const auto failedValue = evaluate(
          renderer, runtime, model, resources, state, 2, 0, nullptr,
          std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
          SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
      expect(failedValue.submitReady &&
                 failedValue.submitReady->commands.size() == 1 &&
                 failedValue.submitReady->commands.front().sourceObject == 2 &&
                 failedValue.diagnostics.empty(),
             "a hidden text callback error keeps compatibility's empty-string "
             "fallback and does not abort the following image");
    }
  }
}

void testMusicSelectHiddenTextStillUpdatesFollowingImage() {
  for (const bool timerHidden : {false, true}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(3, {.x = 0, .y = 0, .w = 10, .h = 10});
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    model.model.header.type = 5;
    model.model.stringProperties.push_back(
        {.id = SkinStringPropertyId{1}, .source = runtime.textValueCallback()});
    model.model.booleanProperties = {
        {.id = SkinBooleanPropertyId{1}, .source = runtime.textHiddenCallback()},
        {.id = SkinBooleanPropertyId{2}, .source = runtime.textSeenCallback()}};
    model.model.timerProperties.push_back(
        {.id = SkinTimerPropertyId{1}, .source = SkinBuiltinPropertySelector{1}});
    SkinSongListPresentation child{
        .object = 2, .destination = destination(2, 1, 10.0).presentation};
    if (timerHidden) {
      child.destination.timer = SkinTimerPropertyId{1};
    } else {
      child.destination.drawCondition = SkinBooleanPropertyId{1};
    }
    SkinSongListObject songList{.text = {child}};
    model.model.objects = {
        {.id = 1, .authoredName = "song-list", .payload = std::move(songList),
         .authoredOrdinal = 1, .critical = true},
        textObject(2, true, SkinStringPropertyId{1}), imageObject(3, 3, true)};
    auto wrapper = destination(1, 10, 0.0);
    wrapper.presentation.frames.clear();
    auto following = destination(3, 20, 60.0);
    following.presentation.drawCondition = SkinBooleanPropertyId{2};
    model.model.destinations = {std::move(wrapper), std::move(following)};
    MusicSelectSongListFrame frame;
    const auto result = evaluate(
        renderer, runtime, model, resources, state, 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, nullptr, nullptr, &frame,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    expect(result.submitReady && result.submitReady->commands.size() == 1 &&
               result.submitReady->commands.front().sourceObject == 3 &&
               result.diagnostics.empty(),
           "runtime-hidden song-list text resolves its value before following "
           "objects without requiring a font atlas");
  }
}

void testMusicSelectHiddenImageStillUpdatesSourceTimer() {
  for (const bool timerHidden : {false, true}) {
    RuntimeHarness runtime("(function() text_observed=true return 0 end)()");
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(3, {.x = 0, .y = 0, .w = 10, .h = 10});
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    model.model.header.type = 5;
    model.model.booleanProperties = {
        {.id = SkinBooleanPropertyId{1}, .source = runtime.textHiddenCallback()},
        {.id = SkinBooleanPropertyId{2}, .source = runtime.textSeenCallback()}};
    model.model.timerProperties = {
        {.id = SkinTimerPropertyId{1}, .source = runtime.parityCallback()},
        {.id = SkinTimerPropertyId{2}, .source = SkinBuiltinPropertySelector{1}}};
    auto image = imageObject(2, 2, true);
    auto &sprite = std::get<SkinImageObject>(image.payload).orderedStates.front();
    sprite.timer = SkinTimerPropertyId{1};
    sprite.cycleMillis = 100;
    SkinSongListPresentation child{
        .object = 2, .destination = destination(2, 1, 10.0).presentation};
    if (timerHidden) {
      child.destination.timer = SkinTimerPropertyId{2};
    } else {
      child.destination.drawCondition = SkinBooleanPropertyId{1};
    }
    SkinSongListObject songList{.label = {child}};
    model.model.objects = {
        {.id = 1, .authoredName = "song-list", .payload = std::move(songList),
         .authoredOrdinal = 1, .critical = true},
        std::move(image), imageObject(3, 3, true)};
    auto wrapper = destination(1, 10, 0.0);
    wrapper.presentation.frames.clear();
    auto following = destination(3, 20, 60.0);
    following.presentation.drawCondition = SkinBooleanPropertyId{2};
    model.model.destinations = {std::move(wrapper), std::move(following)};
    MusicSelectSongListFrame frame;
    const auto result = evaluate(
        renderer, runtime, model, resources, state, 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, nullptr, nullptr, &frame,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    expect(result.submitReady && result.submitReady->commands.size() == 1 &&
               result.submitReady->commands.front().sourceObject == 3 &&
               result.diagnostics.empty(),
           "runtime-hidden song-list image evaluates its animated source timer "
           "before following objects without loading its texture");
  }
}

void testMusicSelectNullNumberSkipsDestinationCallback() {
  RuntimeHarness runtime("(function() text_observed=true return true end)()");
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(3, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.header.type = 5;
  model.model.booleanProperties = {
      {.id = SkinBooleanPropertyId{1}, .source = runtime.textSeenCallback()},
      {.id = SkinBooleanPropertyId{2}, .source = runtime.parityCallback()}};
  SkinNumberObject number;
  number.digits.positive = glyphSprite(2, glyphRegions(10));
  number.digits.glyphsPerAnimationFrame = 10;
  number.digitCount = 2;
  SkinSongListPresentation child{
      .object = 2, .destination = destination(2, 1, 10.0).presentation};
  child.destination.drawCondition = SkinBooleanPropertyId{2};
  SkinSongListObject songList{.level = {child}};
  model.model.objects = {
      {.id = 1, .authoredName = "song-list", .payload = std::move(songList),
       .authoredOrdinal = 1, .critical = true},
      {.id = 2, .authoredName = "null-level", .payload = std::move(number),
       .authoredOrdinal = 2, .critical = true},
      imageObject(3, 3, true)};
  auto wrapper = destination(1, 10, 0.0);
  wrapper.presentation.frames.clear();
  auto following = destination(3, 20, 60.0);
  following.presentation.drawCondition = SkinBooleanPropertyId{1};
  model.model.destinations = {std::move(wrapper), std::move(following)};
  MusicSelectSongListFrame frame;
  const auto result = evaluate(
      renderer, runtime, model, resources, state, 1, 0, nullptr,
      std::nullopt, nullptr, 1, false, nullptr, nullptr, &frame,
      SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "a null nested number property suppresses its destination callback "
         "before following objects prepare");
}

void testMouseRectUsesAuthoredOriginAndViewportBeforeRotationAndStretch() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {imageObject(1, 1, true)};
  auto image = destination(1, 10, 10.0);
  image.presentation.mouseRect = {.x = 0, .y = 0, .width = 10, .height = 10};
  image.presentation.stretch = SkinStretchMode::NoResize;
  image.presentation.frames.front().angleDegrees = 90;
  image.presentation.offsetIds = {10};
  state.offsets[10] = {.value = {.x = 100, .y = 50, .w = 20, .h = 10},
                       .supported = true};
  model.model.destinations = {image};
  const auto playViewport = evaluatePlaySkinViewport(
      {.width = 1280.0, .height = 720.0},
      {.x = 100.0, .y = 200.0, .width = 640.0, .height = 360.0}, {});
  const auto uiPoint = [&](double x, double y) {
    const auto &m = playViewport.authoredToUi;
    return UiLogicalPoint{.x = static_cast<float>(m.m00*x + m.m01*y + m.tx),
                          .y = static_cast<float>(m.m10*x + m.m11*y + m.ty)};
  };
  const std::optional<UiLogicalPoint> points[] = {
      {}, uiPoint(100, 65), uiPoint(110, 75), uiPoint(111, 75), uiPoint(110, 64)};
  for (std::size_t index = 0; index < std::size(points); ++index) {
    const auto result = evaluate(
        renderer, runtime, model, resources, state, index + 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, &playViewport, nullptr, nullptr,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility}, points[index]);
    const bool visible = index == 1 || index == 2;
    expect(result.submitReady && result.submitReady->commands.size() == (visible ? 1U : 0U),
           "mouseRect includes its authored edges after runtime offsets and "
           "inverse viewport projection, independent of rotation/stretch");
  }
}

void testMusicSelectLevelMouseRectUsesItsRowPrepareOffset() {
  for (const bool inside : {false, true}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(2, {.x = 0, .y = 0, .w = 10, .h = 10});
    resources.addImageAtlas(3, glyphRegions(10), 100, 20);
    FakeState state;
    SkinNumberObject number;
    number.digits.positive = glyphSprite(3, glyphRegions(10));
    number.digits.glyphsPerAnimationFrame = 10;
    number.digitCount = 1;
    auto level = destination(3, 2, 5.0).presentation;
    level.mouseRect = {.x = 0, .y = 0, .width = 10, .height = 10};
    SkinSongListObject songList{
        .center = 0,
        .listOn = {{.object = 2, .destination = destination(2, 1, 100.0).presentation}},
        .level = {{.object = 3, .destination = level}}};
    ValidatedBeatorajaSkinModel model;
    model.model.header.type = 5;
    model.model.objects = {
        {.id = 1, .authoredName = "song-list", .payload = std::move(songList),
         .authoredOrdinal = 1, .critical = true}, imageObject(2, 2, true),
        {.id = 3, .authoredName = "level", .payload = std::move(number),
         .authoredOrdinal = 3, .critical = true}};
    auto wrapper = destination(1, 10, 0.0);
    wrapper.presentation.frames.clear();
    model.model.destinations = {wrapper};
    MusicSelectSongListFrame frame;
    frame.bars = {{.kind = MusicSelectBarKind::Song, .exists = true, .level = 7}};
    const auto result = evaluate(
        renderer, runtime, model, resources, state, 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, nullptr, nullptr, &frame,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility},
        UiLogicalPoint{.x = inside ? 110.0F : 10.0F, .y = 675.0F});
    bool levelDrawn = false;
    if (result.submitReady) {
      levelDrawn = std::ranges::any_of(result.submitReady->commands,
          [](const auto &command) { return command.sourceObject == 3; });
    }
    expect(result.submitReady && levelDrawn == inside,
           "nested song level tests mouseRect after adding the prepared row origin");
  }
}

void testCompatibilityImageUsesBeatorajaBilinearFilter() {
  for (const bool compatibility : {false, true}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    model.model.objects = {imageObject(1, 1, true)};
    auto image = destination(1, 10, 10.0);
    image.presentation.filter = SkinFilterMode::Linear;
    model.model.destinations = {image};
    for (const bool unity : {false, true}) {
      if (unity) {
        auto &frame = model.model.destinations.front().presentation.frames.front();
        frame.width = 10.0;
        frame.height = 10.0;
      }
      const auto result = evaluate(
          renderer, runtime, model, resources, state, unity ? 2 : 1, 0,
          nullptr, std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
          SkinSafetyPolicy{compatibility ? SkinSafetyLevel::BeatorajaCompatibility
                                         : SkinSafetyLevel::Standard});
      const auto *quad = result.submitReady && !result.submitReady->commands.empty()
          ? std::get_if<SkinTexturedQuadCommand>(&result.submitReady->commands.front().payload)
          : nullptr;
      const auto expected = compatibility
          ? (unity ? SkinFilterMode::Nearest : SkinFilterMode::BeatorajaBilinear)
          : SkinFilterMode::Linear;
      expect(quad && quad->state.filter == expected,
             "compatibility scaled filter uses Beatoraja bilinear and unity "
             "uses nearest, while Standard retains linear");
    }
  }
}

void testCompatibilityFontsSelectTheirOwnSamplingPaths() {
  for (int kind = 0; kind < 6; ++kind) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    auto atlas = kind == 0 ? avAtlas()
                 : kind == 1 ? bitmapAtlas(0)
                 : kind == 2 ? bitmapAtlas(1) : lr2ImageAtlas();
    if (kind == 2) atlas.glyphs.at(U'A').bitmapFontType = 0;
    if (kind >= 3) atlas.glyphs.at(U'A').region.h = 10;
    resources.addTextAtlas(1, atlas);
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    auto text = textObject(1, true);
    std::get<SkinTextObject>(text.payload).literal = "A";
    model.model.objects = {std::move(text)};
    auto presented = destination(1, 10, 10.0);
    presented.presentation.frames.front().width = 100;
    presented.presentation.frames.front().height = kind == 5 ? 20 : 10;
    presented.presentation.filter = (kind == 1 || kind == 2 || kind == 3)
        ? SkinFilterMode::Nearest : SkinFilterMode::Linear;
    model.model.destinations = {presented};
    const auto result = evaluate(
        renderer, runtime, model, resources, state, 1, 0, nullptr,
        std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
        SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    const auto *run = result.submitReady && result.submitReady->commands.size() == 1
        ? std::get_if<SkinGlyphRunCommand>(&result.submitReady->commands.front().payload)
        : nullptr;
    const auto expected = kind == 0 || kind == 2 ? SkinFilterMode::Linear
        : kind == 1 || kind == 5 ? SkinFilterMode::BeatorajaBilinear
                                : SkinFilterMode::Nearest;
    expect(run && run->state.filter == expected &&
               (kind != 2 || (run->state.distanceField.has_value() &&
                             !run->fallbackColorOverlays.empty() &&
                             run->fallbackColorFilter == SkinFilterMode::BeatorajaBilinear)),
           "scalable, bitmap, distance-field and LR2 fonts preserve their "
           "distinct compatibility sampling paths");
  }
}

void testLr2ImageFontSplitsMixedGlyphFiltersWithoutReordering() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  auto atlas = lr2ImageAtlas();
  atlas.glyphs.at(U'A').region.h = 10;
  resources.addTextAtlas(1, atlas);
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto text = textObject(1, true);
  std::get<SkinTextObject>(text.payload).literal = "ABA";
  model.model.objects = {std::move(text)};
  auto presented = destination(1, 10, 10.0);
  presented.presentation.frames.front().width = 100;
  presented.presentation.frames.front().height = 10;
  presented.presentation.filter = SkinFilterMode::Linear;
  presented.presentation.blend = SkinBlendMode::Additive;
  model.model.destinations = {presented};
  const auto result = evaluate(
      renderer, runtime, model, resources, state, 1, 0, nullptr,
      std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
      SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "LR2 mixed intrinsic glyph heights split adjacent sampling runs");
  if (!result.submitReady || result.submitReady->commands.size() != 3) return;
  for (std::size_t index = 0; index < 3; ++index) {
    const auto *run = std::get_if<SkinGlyphRunCommand>(&result.submitReady->commands[index].payload);
    expect(run && run->glyphs.size() == 1 &&
               run->glyphs.front().codepoint == (index == 1 ? U'B' : U'A') &&
               run->state.filter == (index == 1 ? SkinFilterMode::BeatorajaBilinear
                                                : SkinFilterMode::Nearest) &&
               run->state.blend == SkinBlendMode::Additive,
           "LR2 split commands keep authored glyph order, exact filtering and blend");
  }
}

void testFontTextUsesRetainedBlendAcrossObjectsAndFrames() {
  for (const int fontKind : {0, 1, 2}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
    resources.addTextAtlas(2, fontKind == 0 ? avAtlas()
                              : fontKind == 1 ? bitmapAtlas(0)
                                              : lr2ImageAtlas());
    FakeState state;
    ValidatedBeatorajaSkinModel model;
    auto text = textObject(2, true);
    std::get<SkinTextObject>(text.payload).literal = "A";
    model.model.objects = {imageObject(1, 1, true), std::move(text)};
    auto image = destination(1, 10, 10.0);
    image.presentation.blend = SkinBlendMode::Additive;
    image.presentation.loop = 0;
    auto presentedText = destination(2, 20, 60.0);
    presentedText.presentation.blend = SkinBlendMode::Multiply;
    presentedText.presentation.loop = 0;
    model.model.destinations = {image, presentedText};
    const auto runFrame = [&](std::uint64_t frame, std::uint64_t session = 1) {
      return evaluate(renderer, runtime, model, resources, state, frame, 0,
                      nullptr, std::nullopt, nullptr, session, false, nullptr,
                      nullptr, nullptr,
                      SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    };
    const auto expectTextBlend = [&](const SkinFrameEvaluationResult &result,
                                     SkinBlendMode blend,
                                     std::string_view message) {
      const SkinGlyphRunCommand *run = nullptr;
      if (result.submitReady) {
        for (const auto &command : result.submitReady->commands) {
          if (command.sourceObject == 2) {
            run = std::get_if<SkinGlyphRunCommand>(&command.payload);
          }
        }
      }
      expect(run && run->state.blend == blend, message);
    };
    const auto expected = fontKind == 2 ? SkinBlendMode::Multiply
                                         : SkinBlendMode::Additive;
    expectTextBlend(runFrame(1), expected,
                    "font text inherits additive image blend; LR2 image text "
                    "sets its authored blend");
    model.model.destinations.erase(model.model.destinations.begin());
    expectTextBlend(runFrame(2), expected,
                    "font text retains the last drawn blend across frames");
    expectTextBlend(runFrame(3, 2),
                    fontKind == 2 ? SkinBlendMode::Multiply
                                  : SkinBlendMode::Normal,
                    "a new skin session starts font text with normal blend");
    if (fontKind != 2) {
      model.model.objects.push_back(imageObject(3, 999, true));
      model.model.destinations = {image, destination(3, 15, 20.0), presentedText};
      const auto rejected = runFrame(4, 2);
      expect(!rejected.submitReady,
             "a missing critical image rejects the whole blend candidate");
      model.model.destinations = {presentedText};
      expectTextBlend(runFrame(5, 2), SkinBlendMode::Normal,
                      "a rejected evaluation cannot advance retained blend");

      auto invisible = image;
      invisible.presentation.frames.front().rgba[3] = 0;
      model.model.destinations = {invisible, presentedText};
      expectTextBlend(runFrame(6, 2), SkinBlendMode::Normal,
                      "a zero-alpha ordinary image does not set retained blend");
      invisible = image;
      invisible.presentation.frames.front().clip =
          SkinSourceRect{.x = 2000, .y = 2000, .w = 10, .h = 10};
      model.model.destinations = {invisible, presentedText};
      expectTextBlend(runFrame(7, 2), SkinBlendMode::Normal,
                      "an image rejected by its outer clip does not set blend");
      model.model.destinations = {image, presentedText};
      expectTextBlend(runFrame(8, 2), SkinBlendMode::Additive,
                      "an actual image draw still updates retained blend");
      auto replacement = model;
      replacement.model.destinations = {presentedText};
      expectTextBlend(evaluate(
                          renderer, runtime, replacement, resources, state, 9, 0,
                          nullptr, std::nullopt, nullptr, 2, false, nullptr,
                          nullptr, nullptr,
                          SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility}),
                      SkinBlendMode::Normal,
                      "replacement skin models do not inherit renderer blend");
    }
  }
}

void testTransparentMusicSelectLevelDoesNotChangeRetainedFontBlend() {
  for (const bool bitmap : {false, true}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(2, {.x = 0, .y = 0, .w = 10, .h = 10});
    resources.addImageAtlas(3, glyphRegions(10), 100, 20);
    resources.addTextAtlas(4, bitmap ? bitmapAtlas(0) : avAtlas());
    FakeState state;
    SkinNumberObject number;
    number.digits.positive = glyphSprite(3, glyphRegions(10));
    number.digits.glyphsPerAnimationFrame = 10;
    number.digitCount = 1;
    auto level = destination(3, 2, 5.0).presentation;
    level.blend = SkinBlendMode::Additive;
    level.frames.front().rgba[3] = 0;
    SkinSongListObject songList{
        .center = 0,
        .listOn = {{.object = 2,
                    .destination = destination(2, 1, 100.0).presentation}},
        .level = {{.object = 3, .destination = std::move(level)}}};
    auto text = textObject(4, true);
    std::get<SkinTextObject>(text.payload).literal = "A";
    ValidatedBeatorajaSkinModel model;
    model.model.header.type = 5;
    model.model.objects = {
        {.id = 1, .authoredName = "song-list", .payload = std::move(songList),
         .authoredOrdinal = 1, .critical = true},
        imageObject(2, 2, true),
        {.id = 3, .authoredName = "transparent-level", .payload = std::move(number),
         .authoredOrdinal = 3, .critical = true},
        std::move(text)};
    auto wrapper = destination(1, 10, 0.0);
    wrapper.presentation.frames.clear();
    model.model.destinations = {std::move(wrapper), destination(4, 20, 60.0)};
    MusicSelectSongListFrame frame;
    frame.bars = {{.kind = MusicSelectBarKind::Song, .exists = true, .level = 7}};
    const auto runFrame = [&](std::uint64_t serial) {
      return evaluate(
          renderer, runtime, model, resources, state, serial, 0, nullptr,
          std::nullopt, nullptr, 1, false, nullptr, nullptr, &frame,
          SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
    };
    const auto expectNormalFontBlend = [&](const SkinFrameEvaluationResult &result,
                                           std::string_view message) {
      const SkinGlyphRunCommand *run = nullptr;
      if (result.submitReady) {
        for (const auto &command : result.submitReady->commands) {
          if (command.sourceObject == 4) {
            run = std::get_if<SkinGlyphRunCommand>(&command.payload);
          }
        }
      }
      expect(run && run->state.blend == SkinBlendMode::Normal, message);
    };
    const auto first = runFrame(1);
    expect(first.submitReady &&
               std::ranges::none_of(first.submitReady->commands,
                   [](const auto &command) { return command.sourceObject == 3; }),
           "a transparent nested numeric level performs no image draw");
    expectNormalFontBlend(first,
        "a transparent additive level does not affect the following font blend");
    model.model.destinations.erase(model.model.destinations.begin());
    expectNormalFontBlend(runFrame(2),
        "a transparent nested level cannot contaminate retained font blend next frame");
  }
}

void testWarmedTextStillHonorsRemainingFrameGlyphBudget() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, avAtlas());
  resources.addTextAtlas(2, avAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {textObject(2, true)};
  model.model.destinations = {destination(2, 20, 60.0)};
  const auto warm = evaluate(renderer, runtime, model, resources, state);
  expect(warm.submitReady.has_value(), "short text warms the decoding cache");

  auto prefix = textObject(1, true);
  std::get<SkinTextObject>(prefix.payload).literal.assign(
      SkinCommandPolicy::maximumGlyphInstances - 1, 'A');
  model.model.objects.insert(model.model.objects.begin(), std::move(prefix));
  model.model.destinations.insert(model.model.destinations.begin(),
                                  destination(1, 10, 10.0));
  const auto exhausted = evaluate(renderer, runtime, model, resources, state, 2);
  expect(!exhausted.submitReady &&
             hasDiagnostic(exhausted, "skin.renderer.command.limit"),
         "cached two-glyph text rejects when earlier commands leave only one glyph");
}

void testTextGlyphLimitFailsBeforePublishingACommand() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, avAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  auto oversized = textObject(1, true);
  std::get<SkinTextObject>(oversized.payload)
      .literal.assign(SkinCommandPolicy::maximumGlyphInstances + 1, 'A');
  model.model.objects.push_back(std::move(oversized));
  model.model.destinations.push_back(destination(1, 10, 10.0));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(!result.submitReady &&
             hasDiagnostic(result, "skin.renderer.command.limit"),
         "oversized text is rejected before a glyph-run can be published");
}

void testTextAlignmentWrappingAndShrinkUsePreparedAdvances() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, avAtlas());
  resources.addTextAtlas(2, avAtlas());
  resources.addTextAtlas(3, avAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;

  auto centered = textObject(1, true);
  std::get<SkinTextObject>(centered.payload).alignment = 1;
  auto wrapped = textObject(2, true);
  std::get<SkinTextObject>(wrapped.payload).wrapping = true;
  auto shrunk = textObject(3, true);
  auto &shrunkText = std::get<SkinTextObject>(shrunk.payload);
  shrunkText.literal = "AVAV";
  shrunkText.overflow = 1;
  model.model.objects = {std::move(centered), std::move(wrapped),
                         std::move(shrunk)};

  auto centerDestination = destination(1, 10, 100.0);
  centerDestination.presentation.frames.front().width = 100.0;
  centerDestination.presentation.frames.front().height = 20.0;
  auto wrapDestination = destination(2, 20, 200.0);
  wrapDestination.presentation.frames.front().width = 12.0;
  wrapDestination.presentation.frames.front().height = 20.0;
  auto shrinkDestination = destination(3, 30, 300.0);
  shrinkDestination.presentation.frames.front().width = 23.0;
  shrinkDestination.presentation.frames.front().height = 20.0;
  model.model.destinations = {std::move(centerDestination),
                              std::move(wrapDestination),
                              std::move(shrinkDestination)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "centered, wrapped, and shrunk text all lower");
  if (!result.submitReady || result.submitReady->commands.size() != 3) {
    return;
  }
  const auto &centerRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[0].payload);
  const auto &wrapRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[1].payload);
  const auto &shrinkRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[2].payload);
  expect(centerRun.glyphs[0].vertices[0].x == 88.5F &&
             centerRun.glyphs[1].vertices[0].x == 99.5F,
         "center alignment uses the kerned run width around its anchor");
  expect(wrapRun.glyphs[1].vertices[0].x == 200.0F &&
             wrapRun.glyphs[1].vertices[0].y > wrapRun.glyphs[0].vertices[0].y,
         "wrapping starts the second glyph on the next prepared line");
  expect(
      shrinkRun.glyphs.size() == 4 &&
          shrinkRun.glyphs[1].vertices[0].x == 305.5F,
      "shrink scales horizontal advances and kerning without scaling height");
}

void testTextWordWrapAndMultilineTruncateMatchGlyphLayoutBoundaries() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addTextAtlas(1, avAtlas());
  resources.addTextAtlas(2, avAtlas());
  resources.addTextAtlas(3, avAtlas());
  FakeState state;
  ValidatedBeatorajaSkinModel model;

  auto wordWrapped = textObject(1, true);
  auto &wordText = std::get<SkinTextObject>(wordWrapped.payload);
  wordText.literal = "AV AV";
  wordText.wrapping = true;
  auto multiline = textObject(2, true);
  auto &multilineText = std::get<SkinTextObject>(multiline.payload);
  multilineText.literal = "A\nAVAV\nV";
  multilineText.overflow = 2;
  auto firstTooWide = textObject(3, true);
  auto &wideText = std::get<SkinTextObject>(firstTooWide.payload);
  wideText.literal = "A";
  wideText.overflow = 2;
  model.model.objects = {std::move(wordWrapped), std::move(multiline),
                         std::move(firstTooWide)};

  auto wordDestination = destination(1, 10, 100.0);
  wordDestination.presentation.frames.front().width = 25.0;
  wordDestination.presentation.frames.front().height = 20.0;
  auto multilineDestination = destination(2, 20, 200.0);
  multilineDestination.presentation.frames.front().width = 23.0;
  multilineDestination.presentation.frames.front().height = 20.0;
  auto wideDestination = destination(3, 30, 300.0);
  wideDestination.presentation.frames.front().width = 1.0;
  wideDestination.presentation.frames.front().height = 20.0;
  model.model.destinations = {std::move(wordDestination),
                              std::move(multilineDestination),
                              std::move(wideDestination)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "word-wrapped and truncated text lower deterministically");
  if (!result.submitReady || result.submitReady->commands.size() != 3) {
    return;
  }
  const auto &wordRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[0].payload);
  const auto &multilineRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[1].payload);
  const auto &wideRun =
      std::get<SkinGlyphRunCommand>(result.submitReady->commands[2].payload);
  expect(wordRun.glyphs.size() == 4 &&
             wordRun.glyphs[2].vertices[0].x ==
                 wordRun.glyphs[0].vertices[0].x &&
             wordRun.glyphs[2].vertices[0].y > wordRun.glyphs[0].vertices[0].y,
         "word wrap removes boundary whitespace and moves the whole next word");
  expect(multilineRun.glyphs.size() == 3 &&
             multilineRun.glyphs[0].codepoint == U'A' &&
             multilineRun.glyphs[1].codepoint == U'A' &&
             multilineRun.glyphs[2].codepoint == U'V',
         "truncate stops after the first overflowing hard line");
  expect(wideRun.glyphs.size() == 1 && wideRun.glyphs[0].codepoint == U'A',
         "truncate retains a first glyph wider than the destination");
}

void testFalseDestinationSkipsSliderAndGraphSourceAndValueCallbacks() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(30, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;

  SkinSpriteFrames sprite =
      glyphSprite(30, {{.x = 0, .y = 0, .w = 10, .h = 10}}, 100);
  sprite.timer = SkinTimerPropertyId{1};
  SkinSliderObject slider;
  slider.knob = sprite;
  slider.value = SkinFloatPropertyId{1};
  SkinGraphObject graph;
  graph.fill = sprite;
  graph.value = SkinFloatPropertyId{2};

  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties.push_back({.id = SkinBooleanPropertyId{1},
                                           .source = runtime.falseCallback(),
                                           .authoredOrdinal = 1});
  model.model.timerProperties.push_back(
      {.id = SkinTimerPropertyId{1},
       .source = runtime.forbiddenTimerCallback(),
       .authoredOrdinal = 2});
  model.model.floatProperties = {{.id = SkinFloatPropertyId{1},
                                  .domain = SkinFloatPropertyDomain::Rate,
                                  .source = runtime.failCallback(),
                                  .authoredOrdinal = 3},
                                 {.id = SkinFloatPropertyId{2},
                                  .domain = SkinFloatPropertyDomain::Rate,
                                  .source = runtime.failCallback(),
                                  .authoredOrdinal = 4}};
  model.model.objects = {{.id = 1,
                          .authoredName = "slider",
                          .payload = std::move(slider),
                          .authoredOrdinal = 1,
                          .critical = true},
                         {.id = 2,
                          .authoredName = "graph",
                          .payload = std::move(graph),
                          .authoredOrdinal = 2,
                          .critical = true}};
  auto sliderDestination = destination(1, 80, 10.0);
  sliderDestination.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  auto graphDestination = destination(2, 81, 60.0);
  graphDestination.presentation.conditions.push_back(SkinBooleanPropertyId{1});
  model.model.destinations = {std::move(sliderDestination),
                              std::move(graphDestination)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty(),
         "false destinations skip slider/graph source timers and values");
}

void testSliderSourceTimerPrecedesValueAndZeroCycleSkipsTimer() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const std::vector<SkinSourceRect> frames = {
      {.x = 0, .y = 0, .w = 10, .h = 10}, {.x = 10, .y = 0, .w = 10, .h = 10}};
  resources.addImageAtlas(30, frames, 20, 10);
  FakeState state;
  state.floatResult = {.value = 0.25, .supported = true};

  SkinSliderObject ordered;
  ordered.knob = glyphSprite(30, frames, 100);
  ordered.knob.timer = SkinTimerPropertyId{1};
  ordered.value = SkinFloatPropertyId{1};
  ordered.direction = 1;
  ordered.range = 40.0;
  SkinSliderObject zeroCycle;
  zeroCycle.knob = glyphSprite(30, frames, 0);
  zeroCycle.knob.timer = SkinTimerPropertyId{2};
  zeroCycle.value = SkinFloatPropertyId{2};

  ValidatedBeatorajaSkinModel model;
  model.model.timerProperties = {{.id = SkinTimerPropertyId{1},
                                  .source = runtime.orderedTimerCallback(),
                                  .authoredOrdinal = 1},
                                 {.id = SkinTimerPropertyId{2},
                                  .source = runtime.forbiddenTimerCallback(),
                                  .authoredOrdinal = 2}};
  model.model.floatProperties = {
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = runtime.orderedRateCallback(),
       .authoredOrdinal = 3},
      {.id = SkinFloatPropertyId{2},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 95},
       .authoredOrdinal = 4}};
  model.model.objects = {{.id = 1,
                          .authoredName = "ordered-slider",
                          .payload = std::move(ordered),
                          .authoredOrdinal = 1,
                          .critical = true},
                         {.id = 2,
                          .authoredName = "zero-cycle-slider",
                          .payload = std::move(zeroCycle),
                          .authoredOrdinal = 2,
                          .critical = true}};
  auto first = destination(1, 82, 100.0);
  first.presentation.loop = 0;
  auto second = destination(2, 83, 200.0);
  second.presentation.loop = 0;
  model.model.destinations = {std::move(first), std::move(second)};

  const auto result =
      evaluate(renderer, runtime, model, resources, state, 1, 50'000);
  expect(
      result.submitReady && result.submitReady->commands.size() == 2,
      "slider source timer resolves before value and zero cycle skips timer");
  if (result.submitReady && result.submitReady->commands.size() == 2) {
    const auto &orderedQuad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[0].payload);
    const auto &zeroCycleQuad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[1].payload);
    expect(orderedQuad.vertices[0].x == 120.0F &&
               orderedQuad.vertices[0].u == 0.5F,
           "ordered slider uses timer-selected frame before its rate callback");
    expect(zeroCycleQuad.vertices[0].u == 0.0F,
           "zero-cycle slider selects row zero without invoking its timer");
  }
}

void testSliderDirectionsMoveBeforeSharedProjection() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(30, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.floatResult = {.value = 0.25, .supported = true};
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 91},
       .authoredOrdinal = 1});
  for (std::uint8_t direction = 0; direction < 4; ++direction) {
    SkinSliderObject slider;
    slider.knob = glyphSprite(30, {{.x = 0, .y = 0, .w = 10, .h = 10}});
    slider.value = SkinFloatPropertyId{1};
    slider.direction = direction;
    slider.range = 40.0;
    const SkinObjectId id = static_cast<SkinObjectId>(direction + 1);
    model.model.objects.push_back({.id = id,
                                   .authoredName = "slider",
                                   .payload = std::move(slider),
                                   .authoredOrdinal = id,
                                   .critical = true});
    auto presented = destination(id, 90 + direction, 100.0);
    presented.presentation.frames.front().y = 20.0;
    presented.presentation.frames.front().width = 40.0;
    presented.presentation.frames.front().height = 30.0;
    model.model.destinations.push_back(std::move(presented));
  }

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 4,
         "all four slider directions emit one moved knob");
  if (!result.submitReady || result.submitReady->commands.size() != 4) {
    return;
  }
  const auto &up = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &right = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  const auto &down = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[2].payload);
  const auto &left = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[3].payload);
  expect(up.vertices[0].x == 100.0F && up.vertices[0].y == 690.0F,
         "slider direction zero moves upward in authored space");
  expect(right.vertices[0].x == 110.0F && right.vertices[0].y == 700.0F,
         "slider direction one moves right in authored space");
  expect(down.vertices[0].x == 100.0F && down.vertices[0].y == 710.0F,
         "slider direction two moves downward in authored space");
  expect(left.vertices[0].x == 90.0F && left.vertices[0].y == 700.0F,
         "slider direction three moves left in authored space");
}

void testNonCardinalSliderDirectionDrawsWithoutMotion() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(30, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.floatResult = {.value = 0.25, .supported = true};
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 91},
       .authoredOrdinal = 1});
  SkinSliderObject slider;
  slider.knob = glyphSprite(30, {{.x = 0, .y = 0, .w = 10, .h = 10}});
  slider.value = SkinFloatPropertyId{1};
  slider.direction = -44;
  slider.range = 40.0;
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "non-cardinal-slider",
                                 .payload = std::move(slider),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 90, 100.0);
  presented.presentation.frames.front().y = 20.0;
  presented.presentation.frames.front().width = 40.0;
  presented.presentation.frames.front().height = 30.0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1 &&
             result.diagnostics.empty(),
         "a non-cardinal Slider angle remains a submitted object");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &quad = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands.front().payload);
  expect(quad.vertices[0].x == 100.0F && quad.vertices[0].y == 700.0F,
         "a non-cardinal Slider angle draws with Beatoraja's zero displacement");
}

void testGraphCropsLeftOrBottomWithJavaTruncation() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 9, .h = 7};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.floatResult = {.value = 0.5, .supported = true};
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 92},
       .authoredOrdinal = 1});
  for (int direction = 0; direction < 2; ++direction) {
    SkinGraphObject graph;
    graph.fill = glyphSprite(31, {region});
    graph.value = SkinFloatPropertyId{1};
    graph.direction = direction;
    const SkinObjectId id = static_cast<SkinObjectId>(direction + 1);
    model.model.objects.push_back({.id = id,
                                   .authoredName = "graph",
                                   .payload = std::move(graph),
                                   .authoredOrdinal = id,
                                   .critical = true});
    auto presented = destination(id, 100 + direction, 100.0);
    presented.presentation.frames.front().y = 20.0;
    presented.presentation.frames.front().width = 40.0;
    presented.presentation.frames.front().height = 30.0;
    model.model.destinations.push_back(std::move(presented));
  }

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 2,
         "horizontal and vertical graphs each emit one cropped quad");
  if (!result.submitReady || result.submitReady->commands.size() != 2) {
    return;
  }
  const auto &horizontal = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &vertical = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  expect(
      horizontal.vertices[1].x == 120.0F && horizontal.vertices[1].u == 0.14F,
      "horizontal graph truncates nine source pixels to four and halves width");
  expect(
      vertical.vertices[2].y == 685.0F && vertical.vertices[0].v == 0.27F &&
          vertical.vertices[2].v == 0.24F,
      "vertical graph keeps the bottom three source pixels and halves height");
}

void testBuiltinReferenceGraphUsesPreparedSystemImageAndPinnedCrop() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 9, .h = 7};
  resources.addBuiltinImage(110, 31, region, 100, 100);
  FakeState state;
  state.floatResult = {.value = 0.5, .supported = true};
  SkinGraphObject graph;
  graph.builtinImageReference = 110;
  graph.value = SkinFloatPropertyId{1};
  graph.direction = 0;
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 92},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "builtin-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 119, 100.0);
  presented.presentation.frames.front().width = 40.0;
  presented.presentation.frames.front().height = 30.0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "an available built-in graph source emits one cropped quad");
  if (result.submitReady && result.submitReady->commands.size() == 1) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands.front().payload);
    expect(quad.resource == 31 && quad.vertices[1].x == 120.0F &&
               quad.vertices[1].u == 0.14F,
           "built-in graph resolves the system image before the pinned rate crop");
  }
}

void testNegativeDestinationRendersPreparedSystemImage() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 0, .y = 0, .w = 64, .h = 32};
  resources.addBuiltinImage(100, 31, region, 64, 32);
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects.push_back(
      {.id = 1,
       .authoredName = "-100",
       .payload = SkinBuiltinImageObject{.referenceId = 100},
       .authoredOrdinal = 1,
       .critical = true});
  auto presented = destination(1, 119, 100.0);
  presented.presentation.frames.front().x = 25.0;
  presented.presentation.frames.front().y = 40.0;
  presented.presentation.frames.front().width = 128.0;
  presented.presentation.frames.front().height = 64.0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "a negative destination ID draws its available SkinSourceReference");
  if (result.submitReady && result.submitReady->commands.size() == 1) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands.front().payload);
    expect(quad.resource == 31 && quad.vertices[0].x == 25.0F &&
               quad.vertices[1].x == 153.0F,
           "a negative destination uses its authored geometry and prepared "
           "system image");
  }

  FakeResources unavailable;
  const auto missing =
      evaluate(renderer, runtime, model, unavailable, state, 2);
  expect(missing.submitReady && missing.submitReady->commands.empty() &&
             missing.diagnostics.empty(),
         "an unavailable negative SkinSourceReference is a valid empty draw");
}

void testBuiltinReferenceGraphKeepsCollapsedOnePixelCropDrawable() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addBuiltinImage(
      110, 31, {.x = 0, .y = 0, .w = 1, .h = 1}, 2, 1);
  FakeState state;
  state.floatResult = {.value = 0.5, .supported = true};
  SkinGraphObject graph;
  graph.builtinImageReference = 110;
  graph.value = SkinFloatPropertyId{1};
  graph.direction = 0;
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 92},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "builtin-one-pixel-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 120, 100.0);
  presented.presentation.frames.front().width = 40.0;
  presented.presentation.frames.front().height = 30.0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "a partial pinned 1x1 built-in graph still emits its scaled quad");
  if (result.submitReady && result.submitReady->commands.size() == 1) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands.front().payload);
    expect(quad.vertices[1].x == 120.0F && quad.vertices[0].u == 0.0F &&
               quad.vertices[1].u == 0.0F,
           "Java integer crop keeps nonzero destination width with collapsed "
           "source UVs");
  }
}

void testUnavailableBuiltinReferenceSkipsRateLookup() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.floatResult = {.value = 0.5, .supported = true};
  SkinGraphObject graph;
  graph.builtinImageReference = 100;
  graph.value = SkinFloatPropertyId{1};
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 102},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "missing-stage-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  model.model.destinations = {destination(1, 121, 100.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             result.diagnostics.empty() && state.floatCalls == 0,
         "an unavailable chart reference suppresses before its rate lookup");
}

void testExplicitSliderAndGraphRatesRemainUnclamped() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 9, .h = 7};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.floatResult = {.value = 1.5, .supported = true};
  SkinSliderObject slider;
  slider.knob = glyphSprite(31, {region});
  slider.value = SkinFloatPropertyId{1};
  slider.direction = 1;
  slider.range = 40.0;
  SkinGraphObject graph;
  graph.fill = glyphSprite(31, {region});
  graph.value = SkinFloatPropertyId{1};
  graph.direction = 0;

  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 94},
       .authoredOrdinal = 1});
  model.model.objects = {{.id = 1,
                          .authoredName = "unclamped-slider",
                          .payload = std::move(slider),
                          .authoredOrdinal = 1,
                          .critical = true},
                         {.id = 2,
                          .authoredName = "unclamped-graph",
                          .payload = std::move(graph),
                          .authoredOrdinal = 2,
                          .critical = true}};
  auto sliderDestination = destination(1, 102, 100.0);
  sliderDestination.presentation.loop = 0;
  auto graphDestination = destination(2, 103, 100.0);
  graphDestination.presentation.loop = 0;
  model.model.destinations = {std::move(sliderDestination),
                              std::move(graphDestination)};

  const auto aboveOne = evaluate(renderer, runtime, model, resources, state, 1);
  expect(aboveOne.submitReady && aboveOne.submitReady->commands.size() == 2,
         "finite explicit rates above one remain renderable");
  if (aboveOne.submitReady && aboveOne.submitReady->commands.size() == 2) {
    const auto &sliderQuad = std::get<SkinTexturedQuadCommand>(
        aboveOne.submitReady->commands[0].payload);
    const auto &graphQuad = std::get<SkinTexturedQuadCommand>(
        aboveOne.submitReady->commands[1].payload);
    expect(sliderQuad.vertices[0].x == 160.0F,
           "slider consumes the authored rate above one without clamping");
    expect(graphQuad.vertices[1].x == 160.0F &&
               graphQuad.vertices[1].u == 0.23F,
           "graph expands destination and source crop above one");
  }

  state.floatResult.value = -0.5;
  const auto negative = evaluate(renderer, runtime, model, resources, state, 2);
  expect(negative.submitReady && negative.submitReady->commands.size() == 2,
         "finite negative explicit rates preserve pinned flipped geometry");
  if (negative.submitReady && negative.submitReady->commands.size() == 2) {
    const auto &sliderQuad = std::get<SkinTexturedQuadCommand>(
        negative.submitReady->commands[0].payload);
    const auto &graphQuad = std::get<SkinTexturedQuadCommand>(
        negative.submitReady->commands[1].payload);
    expect(sliderQuad.vertices[0].x == 80.0F,
           "negative slider rate moves opposite the authored direction");
    expect(graphQuad.vertices[1].x == 80.0F && graphQuad.vertices[1].u == 0.06F,
           "negative graph rate retains signed source and destination widths");
  }
}

void testNegativeGraphsUseAbsoluteIntrinsicSizeForStretching() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 9, .h = 7};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.floatResult = {.value = -0.5, .supported = true};
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 94},
       .authoredOrdinal = 1});

  for (int direction : {0, 1, 0}) {
    SkinGraphObject graph;
    graph.fill = glyphSprite(31, {region});
    graph.value = SkinFloatPropertyId{1};
    graph.direction = direction;
    const auto id = static_cast<SkinObjectId>(model.model.objects.size() + 1);
    model.model.objects.push_back({.id = id,
                                   .authoredName = "negative-graph",
                                   .payload = std::move(graph),
                                   .authoredOrdinal = id,
                                   .critical = true});
    auto presented = destination(id, 110 + id, 100.0);
    presented.presentation.loop = 0;
    presented.presentation.stretch =
        id == 3 ? SkinStretchMode::KeepAspectRatioFitWidth
                : SkinStretchMode::NoResize;
    model.model.destinations.push_back(std::move(presented));
  }

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "negative graphs render through no-resize and aspect modes");
  if (!result.submitReady || result.submitReady->commands.size() != 3) {
    return;
  }
  const auto &horizontal = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &vertical = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  const auto &aspect = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[2].payload);
  expect(horizontal.vertices[0].x == 88.0F &&
             horizontal.vertices[1].x == 92.0F &&
             horizontal.vertices[0].u == 0.10F &&
             horizontal.vertices[1].u == 0.06F,
         "no-resize centers a positive intrinsic width while retaining "
         "reversed horizontal UVs");
  expect(vertical.vertices[0].y == 709.0F && vertical.vertices[2].y == 706.0F &&
             vertical.vertices[0].v == 0.27F && vertical.vertices[2].v == 0.30F,
         "no-resize centers a positive intrinsic height while retaining "
         "reversed vertical UVs");
  expect(aspect.vertices[0].y == 667.5F && aspect.vertices[2].y == 702.5F,
         "aspect stretching divides by the positive intrinsic source width");
}

void testExtremeFiniteSliderAndGraphRatesFailWithoutPublishing() {
  const auto run = [](bool graphObject) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    const SkinSourceRect region{.x = 10, .y = 20, .w = 9, .h = 7};
    resources.addImage(31, region, 100, 100);
    FakeState state;
    state.floatResult = {.value = std::numeric_limits<double>::max(),
                         .supported = true};
    ValidatedBeatorajaSkinModel model;
    model.model.floatProperties.push_back(
        {.id = SkinFloatPropertyId{1},
         .domain = SkinFloatPropertyDomain::Rate,
         .source = SkinBuiltinPropertySelector{.value = 94},
         .authoredOrdinal = 1});
    if (graphObject) {
      SkinGraphObject graph;
      graph.fill = glyphSprite(31, {region});
      graph.value = SkinFloatPropertyId{1};
      graph.direction = 0;
      model.model.objects.push_back({.id = 1,
                                     .authoredName = "extreme-graph",
                                     .payload = std::move(graph),
                                     .authoredOrdinal = 1,
                                     .critical = true});
    } else {
      SkinSliderObject slider;
      slider.knob = glyphSprite(31, {region});
      slider.value = SkinFloatPropertyId{1};
      slider.direction = 1;
      slider.range = 40.0;
      model.model.objects.push_back({.id = 1,
                                     .authoredName = "extreme-slider",
                                     .payload = std::move(slider),
                                     .authoredOrdinal = 1,
                                     .critical = true});
    }
    auto presented = destination(1, 114, 100.0);
    presented.presentation.loop = 0;
    model.model.destinations = {std::move(presented)};
    return evaluate(renderer, runtime, model, resources, state);
  };

  const auto slider = run(false);
  const auto graph = run(true);
  expect(!slider.submitReady &&
             hasDiagnostic(slider, "skin.renderer.geometry.invalid"),
         "extreme finite slider rates fail atomically before float upload");
  expect(!graph.submitReady &&
             hasDiagnostic(graph, "skin.renderer.geometry.invalid"),
         "extreme finite graph rates fail atomically before float upload");
}

void testSliderAndGraphRatesRoundAtTheJavaFloatBoundary() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 10, .h = 8};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.floatResult = {.value = 0.49999999, .supported = true};
  SkinGraphObject graph;
  graph.fill = glyphSprite(31, {region});
  graph.value = SkinFloatPropertyId{1};
  graph.direction = 0;
  ValidatedBeatorajaSkinModel model;
  model.model.floatProperties.push_back(
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 94},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "float-boundary-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 115, 100.0);
  presented.presentation.loop = 0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "a graph rate just below one half remains renderable");
  if (result.submitReady && result.submitReady->commands.size() == 1) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[0].payload);
    expect(quad.vertices[1].u == 0.15F,
           "graph rate rounds to Java float before the pixel crop");
  }
}

void testIntegerGraphRatesUsePinnedFloatSubtractionOrder() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 10, .h = 8};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.integerResult = {.value = 16'777'217, .supported = true};
  SkinGraphObject graph;
  graph.fill = glyphSprite(31, {region});
  graph.value =
      SkinSliderObject::IntegerRangeSource{.value = SkinIntegerPropertyId{1},
                                           .minimum = 16'777'216,
                                           .maximum = 16'777'217};
  graph.direction = 0;
  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = SkinIntegerPropertyId{1},
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = SkinBuiltinPropertySelector{.value = 95},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "integer-boundary-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 116, 100.0);
  presented.presentation.loop = 0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty(),
         "integer graph casts the value to Java float before subtracting its "
         "large minimum");
}

void testDescendingIntegerGraphRatesUsePinnedDirection() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 10, .h = 8};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.integerResult = {.value = 25, .supported = true};
  SkinGraphObject graph;
  graph.fill = glyphSprite(31, {region});
  graph.value = SkinSliderObject::IntegerRangeSource{
      .value = SkinIntegerPropertyId{1}, .minimum = 100, .maximum = 0};
  graph.direction = 0;
  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = SkinIntegerPropertyId{1},
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = SkinBuiltinPropertySelector{.value = 95},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "descending-range-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 117, 100.0);
  presented.presentation.loop = 0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "descending integer Graph rates remain renderable");
  if (result.submitReady && result.submitReady->commands.size() == 1) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[0].payload);
    expect(quad.vertices[1].u == 0.17F && quad.vertices[1].x == 130.0F,
           "descending range maps value 25 within 100-to-0 to rate 0.75");
  }
}

void testIntegerGraphOverflowRangeDoesNotRejectTheFrame() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  const SkinSourceRect region{.x = 10, .y = 20, .w = 10, .h = 8};
  resources.addImage(31, region, 100, 100);
  FakeState state;
  state.integerResult = {.value = 0, .supported = true};
  SkinGraphObject graph;
  graph.fill = glyphSprite(31, {region});
  graph.value = SkinSliderObject::IntegerRangeSource{
      .value = SkinIntegerPropertyId{1},
      .minimum = std::numeric_limits<int>::min(),
      .maximum = std::numeric_limits<int>::max()};
  graph.direction = 0;
  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties.push_back(
      {.id = SkinIntegerPropertyId{1},
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = SkinBuiltinPropertySelector{.value = 95},
       .authoredOrdinal = 1});
  model.model.objects.push_back({.id = 1,
                                 .authoredName = "overflow-range-graph",
                                 .payload = std::move(graph),
                                 .authoredOrdinal = 1,
                                 .critical = true});
  auto presented = destination(1, 118, 100.0);
  presented.presentation.loop = 0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             !hasDiagnostic(result, "skin.renderer.rate.range"),
         "a Java-overflow integer Graph range is retained but emits no unsafe quad");
}

SkinGaugeObject gaugeObject(FakeResources &resources,
                            SkinGaugeAnimationType animation, int parts = 5) {
  SkinGaugeObject gauge;
  gauge.parts = parts;
  gauge.animation = animation;
  gauge.animationRange = 3;
  gauge.animationCycleMillis = 4;
  for (int role = 0; role < 36; ++role) {
    const SkinResourceId resource = static_cast<SkinResourceId>(100 + role);
    const SkinSourceRect region{.x = 0, .y = 0, .w = 10, .h = 10};
    resources.addImage(resource, region);
    gauge.orderedNodes.push_back(glyphSprite(resource, {region}));
  }
  return gauge;
}

void testGaugeMapsFamiliesRolesAndPartGeometry() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.gaugeResult = {.supported = true,
                       .value = 40.0,
                       .gaugeType = 6,
                       .minimum = 0.0,
                       .maximum = 100.0,
                       .border = 20.0};
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {
      {.id = 1,
       .authoredName = "gauge",
       .payload = gaugeObject(resources, SkinGaugeAnimationType::Increase),
       .authoredOrdinal = 1,
       .critical = true}};
  auto presented = destination(1, 110, 10.0);
  presented.presentation.frames.front().y = 20.0;
  presented.presentation.frames.front().width = 200.0;
  presented.presentation.frames.front().height = 20.0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 5,
         "five-part gauge emits one node per part");
  if (!result.submitReady || result.submitReady->commands.size() != 5) {
    return;
  }
  const std::array<SkinResourceId, 5> resourcesByPart = {118, 122, 120, 120,
                                                         120};
  for (std::size_t part = 0; part < resourcesByPart.size(); ++part) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[part].payload);
    expect(quad.resource == resourcesByPart[part],
           "class gauge maps to the hard family and exact local node role");
    expect(quad.vertices[0].x == 10.0F + 40.0F * part &&
               quad.vertices[1].x == 50.0F + 40.0F * part,
           "gauge part geometry slices the destination left to right");
  }
}

void testResultGaugeRevealCapsAtTheFinalGaugeValue() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.gaugeResult = {.supported = true,
                       .value = 40.0,
                       .gaugeType = 0,
                       .minimum = 0.0,
                       .maximum = 100.0,
                       .border = 0.0};
  ValidatedBeatorajaSkinModel model;
  model.model.header.type = 7;
  auto gauge = gaugeObject(resources, SkinGaugeAnimationType::Increase, 5);
  gauge.animationRange = 0;
  gauge.resultStartMillis = 0;
  gauge.resultEndMillis = 1'000;
  model.model.objects = {{.id = 1,
                          .authoredName = "result-gauge",
                          .payload = std::move(gauge),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 1, 10.0);
  presented.presentation.loop = 0;
  model.model.destinations.push_back(std::move(presented));

  const auto result = evaluate(renderer, runtime, model, resources, state, 1,
                               500'000);
  const auto *secondPart = result.submitReady &&
                                   result.submitReady->commands.size() == 5
                               ? std::get_if<SkinTexturedQuadCommand>(
                                     &result.submitReady->commands[1].payload)
                               : nullptr;
  expect(secondPart != nullptr && secondPart->resource == 104,
         "result gauge reveal grows to max and caps at the final gauge value "
         "instead of scaling that value by progress");
}

void testGaugeSegmentSelectionRoundsAtJavaFloatBoundary() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.gaugeResult = {.supported = true,
                       .value = 197.2418975830078,
                       .gaugeType = 0,
                       .minimum = 0.0,
                       .maximum = 198.51992797851562,
                       .border = 0.0};
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {
      {.id = 1,
       .authoredName = "float-boundary-gauge",
       .payload = gaugeObject(resources, SkinGaugeAnimationType::Increase, 466),
       .authoredOrdinal = 1,
       .critical = true}};
  auto presented = destination(1, 119, 10.0);
  presented.presentation.loop = 0;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 466,
         "large valid gauge emits every authored part");
  if (result.submitReady && result.submitReady->commands.size() == 466) {
    const auto &boundary = std::get<SkinTexturedQuadCommand>(
        result.submitReady->commands[462].payload);
    expect(boundary.resource == 104,
           "gauge filled-part truncation uses pinned Java float arithmetic");
  }
}

void testGaugeAnimationUsesStrictDeadlineAndFlickerOverlayOrder() {
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.gaugeResult = {.supported = true,
                         .value = 60.0,
                         .gaugeType = 0,
                         .minimum = 0.0,
                         .maximum = 100.0,
                         .border = 0.0};
    ValidatedBeatorajaSkinModel model;
    auto gauge = gaugeObject(resources, SkinGaugeAnimationType::Decrease, 5);
    gauge.animationRange = 2;
    model.model.objects = {{.id = 1,
                            .authoredName = "animated-gauge",
                            .payload = std::move(gauge),
                            .authoredOrdinal = 1,
                            .critical = true}};
    auto animatedDestination = destination(1, 120, 10.0);
    animatedDestination.presentation.loop = 0;
    model.model.destinations = {std::move(animatedDestination)};

    const auto initial =
        evaluate(renderer, runtime, model, resources, state, 1, 0);
    const auto advanced =
        evaluate(renderer, runtime, model, resources, state, 2, 1'000);
    const auto exactDeadline =
        evaluate(renderer, runtime, model, resources, state, 3, 5'000);
    expect(initial.submitReady && advanced.submitReady &&
               exactDeadline.submitReady,
           "gauge animation frames evaluate across increasing snapshots");
    if (initial.submitReady && advanced.submitReady &&
        exactDeadline.submitReady) {
      const auto roleAt = [](const SkinFrameEvaluationResult &frame,
                             std::size_t part) {
        return std::get<SkinTexturedQuadCommand>(
                   frame.submitReady->commands[part].payload)
            .resource;
      };
      expect(roleAt(initial, 1) == 100 && roleAt(advanced, 1) == 102 &&
                 roleAt(exactDeadline, 1) == 102,
             "Decrease advances by one only when deadline is strictly less");
    }
  }
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.gaugeResult = {.supported = true,
                         .value = 50.0,
                         .gaugeType = 0,
                         .minimum = 0.0,
                         .maximum = 100.0,
                         .border = 0.0};
    ValidatedBeatorajaSkinModel model;
    model.model.objects = {
        {.id = 1,
         .authoredName = "flicker-gauge",
         .payload = gaugeObject(resources, SkinGaugeAnimationType::Flicker, 2),
         .authoredOrdinal = 1,
         .critical = true}};
    auto flickerDestination = destination(1, 121, 10.0);
    flickerDestination.presentation.loop = 0;
    model.model.destinations = {std::move(flickerDestination)};
    const auto result =
        evaluate(renderer, runtime, model, resources, state, 1, 1'000);
    expect(result.submitReady && result.submitReady->commands.size() == 3,
           "flicker emits the current-part overlay immediately after its base");
    if (result.submitReady && result.submitReady->commands.size() == 3) {
      const std::array<SkinResourceId, 3> expected = {100, 104, 102};
      for (std::size_t command = 0; command < expected.size(); ++command) {
        expect(
            std::get<SkinTexturedQuadCommand>(
                result.submitReady->commands[command].payload)
                    .resource == expected[command],
            "flicker base, active overlay, and empty node keep pinned order");
      }
    }
  }
}

void testHiddenGaugeStillAdvancesAndDirectDrawIgnoresImageTransforms() {
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.booleanResult = {.value = false, .supported = true};
    state.gaugeResult = {.supported = true,
                         .value = 60.0,
                         .gaugeType = 0,
                         .minimum = 0.0,
                         .maximum = 100.0,
                         .border = 0.0};
    ValidatedBeatorajaSkinModel model;
    model.model.booleanProperties = {
        {.id = SkinBooleanPropertyId{1},
         .source = SkinBuiltinPropertySelector{.value = 93},
         .authoredOrdinal = 1},
        {.id = SkinBooleanPropertyId{2},
         .source = SkinBuiltinPropertySelector{.value = 94},
         .authoredOrdinal = 2}};
    model.model.timerProperties.push_back(
        {.id = SkinTimerPropertyId{1},
         .source = SkinBuiltinPropertySelector{.value = 95},
         .authoredOrdinal = 3});
    auto gauge = gaugeObject(resources, SkinGaugeAnimationType::Decrease, 5);
    gauge.animationRange = 2;
    model.model.objects = {{.id = 1,
                            .authoredName = "hidden-gauge",
                            .payload = std::move(gauge),
                            .authoredOrdinal = 1,
                            .critical = true}};
    auto presented = destination(1, 124, 10.0);
    presented.presentation.loop = 0;
    presented.presentation.conditions.push_back(SkinBooleanPropertyId{1});
    presented.presentation.conditions.push_back(SkinBooleanPropertyId{2});
    presented.presentation.offsetIds.push_back(5);
    presented.presentation.timer = SkinTimerPropertyId{1};
    model.model.destinations = {std::move(presented)};

    const auto hidden =
        evaluate(renderer, runtime, model, resources, state, 1, 1'000);
    state.booleanResult.value = true;
    state.offsets.emplace(
        5, SkinPropertyLookup<SkinRuntimeOffset>{.value = {}, .supported = true});
    state.timerResult = 0;
    const auto visible =
        evaluate(renderer, runtime, model, resources, state, 2, 5'000);
    expect(hidden.submitReady && hidden.submitReady->commands.empty() &&
               visible.submitReady && visible.submitReady->commands.size() == 5,
           "condition-hidden gauge advances without emitting commands");
    expect(state.booleanCalls == 3 && state.timerCalls == 2,
           "first false gauge condition skips later conditions, offsets, and "
           "timer before the visible frame");
    if (visible.submitReady && visible.submitReady->commands.size() == 5) {
      expect(std::get<SkinTexturedQuadCommand>(
                 visible.submitReady->commands[1].payload)
                     .resource == 102,
             "visible gauge retains the animation advanced while hidden");
    }
  }
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.gaugeResult = {.supported = true,
                         .value = 100.0,
                         .gaugeType = 0,
                         .minimum = 0.0,
                         .maximum = 100.0,
                         .border = 0.0};
    ValidatedBeatorajaSkinModel model;
    model.model.objects = {
        {.id = 1,
         .authoredName = "direct-gauge",
         .payload = gaugeObject(resources, SkinGaugeAnimationType::Increase, 1),
         .authoredOrdinal = 1,
         .critical = true}};
    auto presented = destination(1, 125, 10.0);
    presented.presentation.frames.front().y = 20.0;
    presented.presentation.frames.front().width = 100.0;
    presented.presentation.frames.front().height = 20.0;
    presented.presentation.frames.front().angleDegrees = 90.0;
    presented.presentation.stretch = SkinStretchMode::NoResize;
    presented.presentation.filter = SkinFilterMode::Linear;
    model.model.destinations = {std::move(presented)};

    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady && result.submitReady->commands.size() == 1,
           "single-part direct gauge emits one node");
    if (result.submitReady && result.submitReady->commands.size() == 1) {
      const auto &quad = std::get<SkinTexturedQuadCommand>(
          result.submitReady->commands[0].payload);
      expect(quad.vertices[0].x == 10.0F && quad.vertices[0].y == 700.0F &&
                 quad.vertices[1].x == 110.0F && quad.vertices[2].y == 680.0F,
             "gauge direct draw ignores destination stretch and rotation");
      expect(quad.state.filter == SkinFilterMode::Nearest,
             "gauge direct draw forces nearest filtering");
    }
  }
}

void testGaugeAnimationStateResetsWhenSessionChangesInSameModelStorage() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources firstResources;
  FakeResources secondResources;
  FakeState state;
  state.gaugeResult = {.supported = true,
                       .value = 60.0,
                       .gaugeType = 0,
                       .minimum = 0.0,
                       .maximum = 100.0,
                       .border = 0.0};
  ValidatedBeatorajaSkinModel model;
  ValidatedBeatorajaSkinModel secondModel;
  auto firstGauge =
      gaugeObject(firstResources, SkinGaugeAnimationType::Decrease, 5);
  firstGauge.animationRange = 2;
  auto secondGauge =
      gaugeObject(secondResources, SkinGaugeAnimationType::Decrease, 5);
  secondGauge.animationRange = 2;
  model.model.objects = {{.id = 1,
                          .authoredName = "first-gauge",
                          .payload = std::move(firstGauge),
                          .authoredOrdinal = 1,
                          .critical = true}};
  secondModel.model.objects = {{.id = 1,
                                .authoredName = "second-gauge",
                                .payload = std::move(secondGauge),
                                .authoredOrdinal = 1,
                                .critical = true}};
  auto firstDestination = destination(1, 126, 10.0);
  firstDestination.presentation.loop = 0;
  auto secondDestination = destination(1, 127, 10.0);
  secondDestination.presentation.loop = 0;
  model.model.destinations = {std::move(firstDestination)};
  secondModel.model.destinations = {std::move(secondDestination)};

  const auto advanced =
      evaluate(renderer, runtime, model, firstResources, state, 1, 1'000);
  model = std::move(secondModel);
  const auto reset = evaluate(renderer, runtime, model, secondResources, state,
                              2, 0, nullptr, std::nullopt, nullptr, 2);
  expect(advanced.submitReady && reset.submitReady &&
             reset.submitReady->commands.size() == 5,
         "gauge session transition evaluates with bounded fresh state");
  if (reset.submitReady && reset.submitReady->commands.size() == 5) {
    expect(std::get<SkinTexturedQuadCommand>(
               reset.submitReady->commands[1].payload)
                   .resource == 100,
           "same-address model replacement cannot inherit prior session "
           "animation");
  }
}

void testGaugeRandomUsesBoundedSessionSourceAndFailsAtomically() {
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.gaugeResult = {.supported = true,
                         .value = 60.0,
                         .gaugeType = 0,
                         .minimum = 0.0,
                         .maximum = 100.0,
                         .border = 0.0};
    FakeGaugeRandom random;
    random.value = 3;
    ValidatedBeatorajaSkinModel model;
    model.model.objects = {
        {.id = 1,
         .authoredName = "random-gauge",
         .payload = gaugeObject(resources, SkinGaugeAnimationType::Random, 5),
         .authoredOrdinal = 1,
         .critical = true}};
    auto presented = destination(1, 122, 10.0);
    presented.presentation.loop = 0;
    model.model.destinations = {std::move(presented)};

    const auto result = evaluate(renderer, runtime, model, resources, state, 1,
                                 1'000, nullptr, std::nullopt, &random);
    expect(result.submitReady && random.calls == 1 && random.lastObject == 1 &&
               random.lastEpoch == 1 && random.lastUpperBound == 4,
           "random gauge advances through the bounded session-owned seam");
  }
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.gaugeResult = {.supported = true,
                         .value = 60.0,
                         .gaugeType = 0,
                         .minimum = 0.0,
                         .maximum = 100.0,
                         .border = 0.0};
    FakeGaugeRandom random;
    random.value = 4;
    ValidatedBeatorajaSkinModel model;
    model.model.objects = {
        {.id = 1,
         .authoredName = "invalid-random-gauge",
         .payload = gaugeObject(resources, SkinGaugeAnimationType::Random, 5),
         .authoredOrdinal = 1,
         .critical = true}};
    auto presented = destination(1, 123, 10.0);
    presented.presentation.loop = 0;
    model.model.destinations = {std::move(presented)};

    const auto result = evaluate(renderer, runtime, model, resources, state, 1,
                                 1'000, nullptr, std::nullopt, &random);
    expect(!result.submitReady &&
               hasDiagnostic(result, "skin.renderer.gauge.random"),
           "out-of-range random gauge result discards a critical frame");
  }
}

void testJudgeLowersRelativeComboBeforeShiftedImage() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(20, {.x = 0, .y = 0, .w = 10, .h = 10}, 20, 10);
  const auto digits = glyphRegions(10);
  resources.addImageAtlas(21, digits, 100, 20);
  FakeState state;
  state.judgeResult = {.supported = true,
                       .optionalZeroBasedGrade = 1,
                       .combo = 42,
                       .maximumGauge = false};

  auto childImage = imageObject(2, 20, false);
  SkinNumberObject childNumber;
  childNumber.digits.positive = glyphSprite(21, digits);
  childNumber.digits.glyphsPerAnimationFrame = 10;
  childNumber.value = SkinIntegerPropertyId{999};
  childNumber.digitCount = 3;
  childNumber.spacing = 2;
  childNumber.alignment = 2;
  childNumber.relativeToJudgeImage = true;

  SkinDestinationBody imageDestination;
  imageDestination.loop = -1;
  imageDestination.frames = {
      {.timeMillis = 0,
       .x = 100.0,
       .y = 200.0,
       .width = 40.0,
       .height = 20.0,
       .clip = SkinSourceRect{.x = 1, .y = 2, .w = 3, .h = 4}}};
  SkinDestinationBody numberDestination;
  numberDestination.loop = -1;
  numberDestination.frames = {
      {.timeMillis = 0,
       .x = -15.0,
       .y = 0.0,
       .width = 10.0,
       .height = 20.0,
       .clip = SkinSourceRect{.x = 5, .y = 6, .w = 7, .h = 8}}};

  SkinJudgeObject judge;
  judge.player = 2;
  judge.shiftImageByHalfDetailWidth = true;
  judge.grades.resize(7);
  judge.grades[1].image = SkinNestedObjectPresentation{
      .object = 2, .destination = imageDestination};
  judge.grades[1].detailNumber = SkinNestedObjectPresentation{
      .object = 3, .destination = numberDestination};

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "judge",
                          .payload = std::move(judge),
                          .authoredOrdinal = 1,
                          .critical = true},
                         std::move(childImage),
                         {.id = 3,
                          .authoredName = "judge-number",
                          .payload = std::move(childNumber),
                          .authoredOrdinal = 3,
                          .critical = false}};
  auto outerDestination = destination(1, 50, 0.0);
  outerDestination.presentation.frames.front().clip =
      SkinSourceRect{.x = 80, .y = 190, .w = 100, .h = 50};
  model.model.destinations = {std::move(outerDestination)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 3,
         "judge emits two combo digits before its selected image");
  if (!result.submitReady || result.submitReady->commands.size() != 3) {
    return;
  }
  expect(result.submitReady->commands[0].sourceObject == 3 &&
             result.submitReady->commands[1].sourceObject == 3 &&
             result.submitReady->commands[2].sourceObject == 2,
         "judge detail commands precede the selected image command");
  expect(std::ranges::all_of(result.submitReady->commands,
                             [](const SkinDrawCommand &command) {
                               return command.authoredOrdinal == 50;
                             }),
         "nested judge commands retain the outer authored ordinal");
  expect(std::ranges::all_of(
             result.submitReady->commands,
             [](const SkinDrawCommand &command) {
               const auto &state =
                   std::get<SkinTexturedQuadCommand>(command.payload).state;
               return state.scissor && state.scissor->x == 80.0 &&
                      state.scissor->y == 480.0 &&
                      state.scissor->width == 100.0 &&
                      state.scissor->height == 50.0;
             }),
         "outer judge clip scopes detail and image while nested clips are "
         "ignored");
  const auto &four = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &two = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  const auto &image = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[2].payload);
  expect(four.vertices[0].u == 0.4F && two.vertices[0].u == 0.2F,
         "judge detail formats the projected combo without reading its ref");
  expect(four.vertices[0].x == 91.0F && two.vertices[0].x == 103.0F &&
             four.vertices[0].y == 520.0F,
         "judge detail destination is relative to the selected image region");
  expect(image.vertices[0].x == 88.0F,
         "judge image shifts left by half the rendered detail width");
}

void testJudgeWithoutWrapperDestinationRendersChildren() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(20, {.x = 0, .y = 0, .w = 10, .h = 10}, 20, 10);
  FakeState state;
  state.judgeResult = {.supported = true,
                       .optionalZeroBasedGrade = 0,
                       .combo = 1,
                       .maximumGauge = false};

  SkinJudgeObject judge;
  judge.grades.resize(7);
  SkinDestinationBody childDestination;
  childDestination.loop = -1;
  childDestination.frames = {
      {.timeMillis = 0, .x = 100.0, .y = 200.0, .width = 40.0, .height = 20.0}};
  judge.grades[0].image = SkinNestedObjectPresentation{
      .object = 2, .destination = std::move(childDestination)};

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "judge",
                          .payload = std::move(judge),
                          .authoredOrdinal = 1,
                          .critical = true},
                         imageObject(2, 20, false)};
  SkinDestination outerDestination;
  outerDestination.object = 1;
  outerDestination.presentation.authoredOrdinal = 51;
  outerDestination.presentation.conditions = {42};
  model.model.destinations = {std::move(outerDestination)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "SkinJudge's constructor destination keeps nested children live when "
         "the authored wrapper has no dst frames or wrapper conditions");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &command = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands.front().payload);
  expect(command.resource == 20 && command.vertices[0].x == 100.0F &&
             command.vertices[0].y == 520.0F,
         "wrapper-less Judge renders its selected child at the child's "
         "destination");
}

void testJudgeMaxGaugeFallsBackImageAndDetailIndependently() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(20, {.x = 0, .y = 0, .w = 10, .h = 10}, 20, 10);
  resources.addImage(22, {.x = 0, .y = 0, .w = 10, .h = 10}, 20, 10);
  const auto digits = glyphRegions(10);
  resources.addImageAtlas(21, digits, 100, 20);
  FakeState state;
  state.judgeResult = {.supported = true,
                       .optionalZeroBasedGrade = 0,
                       .combo = 7,
                       .maximumGauge = true};

  auto gradeZeroImage = imageObject(2, 20, false);
  auto gradeSixImage = imageObject(4, 22, false);
  SkinNumberObject gradeZeroNumber;
  gradeZeroNumber.digits.positive = glyphSprite(21, digits);
  gradeZeroNumber.digits.glyphsPerAnimationFrame = 10;
  gradeZeroNumber.value = SkinIntegerPropertyId{999};
  gradeZeroNumber.digitCount = 1;
  gradeZeroNumber.relativeToJudgeImage = true;

  SkinDestinationBody imageDestination;
  imageDestination.loop = -1;
  imageDestination.frames = {
      {.timeMillis = 0, .x = 100.0, .y = 200.0, .width = 40.0, .height = 20.0}};
  SkinDestinationBody detailDestination;
  detailDestination.loop = -1;
  detailDestination.frames = {
      {.timeMillis = 0, .x = 0.0, .y = 0.0, .width = 10.0, .height = 20.0}};
  detailDestination.offsetIds = {7, 7};

  SkinJudgeObject judge;
  judge.grades.resize(7);
  judge.grades[0].image = SkinNestedObjectPresentation{
      .object = 2, .destination = imageDestination};
  judge.grades[0].detailNumber = SkinNestedObjectPresentation{
      .object = 3, .destination = detailDestination};
  judge.grades[6].image = SkinNestedObjectPresentation{
      .object = 4, .destination = imageDestination};

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "max-judge",
                          .payload = std::move(judge),
                          .authoredOrdinal = 1,
                          .critical = true},
                         std::move(gradeZeroImage),
                         {.id = 3,
                          .authoredName = "max-judge-number",
                          .payload = std::move(gradeZeroNumber),
                          .authoredOrdinal = 3,
                          .critical = false},
                         std::move(gradeSixImage)};
  model.model.destinations = {destination(1, 60, 0.0)};

  BeatorajaSkinConfiguration configuration;
  configuration.offsetsById.emplace(
      7, ConfigOffset{.x = 50, .y = 60, .w = 4, .h = 6});
  const auto result = evaluate(renderer, runtime, model, resources, state, 1, 0,
                               &configuration);
  expect(result.submitReady && result.submitReady->commands.size() == 2,
         "max-gauge judge combines fallback detail with grade-six image");
  if (!result.submitReady || result.submitReady->commands.size() != 2) {
    return;
  }
  const auto &detail = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &image = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  expect(result.submitReady->commands[0].sourceObject == 3 &&
             detail.vertices[0].u == 0.7F,
         "missing grade-six detail independently falls back to grade zero");
  expect(detail.vertices[0].x == 100.0F && detail.vertices[0].y == 520.0F &&
             detail.vertices[2].x == 114.0F && detail.vertices[2].y == 494.0F,
         "relative judge detail offsets resize without translating its origin");
  expect(result.submitReady->commands[1].sourceObject == 4 &&
             image.resource == 22,
         "available grade-six image is selected at maximum gauge");
}

void testHiddenJudgeStillPreparesChildrenInPinnedCallbackOrder() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  resources.addImage(20, {.x = 0, .y = 0, .w = 10, .h = 10});
  FakeState state;
  state.booleanResult = {.value = true, .supported = true};
  state.timerResult = 0;
  state.offsets.emplace(
      5, SkinPropertyLookup<SkinRuntimeOffset>{.value = {}, .supported = true});
  state.judgeResult = {.supported = true,
                       .optionalZeroBasedGrade = 0,
                       .combo = 0,
                       .maximumGauge = false};

  auto childImage = imageObject(2, 20, false);
  auto &sprite =
      std::get<SkinImageObject>(childImage.payload).orderedStates.front();
  sprite.cycleMillis = 100;
  sprite.timer = SkinTimerPropertyId{2};
  SkinDestinationBody childDestination;
  childDestination.loop = 0;
  childDestination.conditions = {SkinBooleanPropertyId{1},
                                 SkinBooleanPropertyId{2}};
  childDestination.timer = SkinTimerPropertyId{1};
  childDestination.offsetIds = {5, 5};
  childDestination.frames = {
      {.timeMillis = 0, .x = 100.0, .y = 200.0, .width = 40.0, .height = 20.0}};
  SkinJudgeObject judge;
  judge.grades.resize(7);
  judge.grades[0].image = SkinNestedObjectPresentation{
      .object = 2, .destination = childDestination};

  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties = {
      {.id = SkinBooleanPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 10},
       .authoredOrdinal = 1},
      {.id = SkinBooleanPropertyId{2},
       .source = SkinBuiltinPropertySelector{.value = 11},
       .authoredOrdinal = 2},
      {.id = SkinBooleanPropertyId{3},
       .source = runtime.falseCallback(),
       .authoredOrdinal = 3}};
  model.model.timerProperties = {
      {.id = SkinTimerPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 20},
       .authoredOrdinal = 3},
      {.id = SkinTimerPropertyId{2},
       .source = SkinBuiltinPropertySelector{.value = 21},
       .authoredOrdinal = 4}};
  model.model.objects = {{.id = 1,
                          .authoredName = "hidden-judge",
                          .payload = std::move(judge),
                          .authoredOrdinal = 1,
                          .critical = true},
                         std::move(childImage)};
  auto outerDestination = destination(1, 61, 0.0);
  outerDestination.presentation.loop = 0;
  outerDestination.presentation.conditions.push_back(SkinBooleanPropertyId{3});
  model.model.destinations = {std::move(outerDestination)};

  const auto hidden =
      evaluate(renderer, runtime, model, resources, state, 1, 1'000);
  expect(hidden.submitReady && hidden.submitReady->commands.empty() &&
             state.accessOrder == std::vector<int>({1'010, 1'011, 2'020, 2'020,
                                                    3'005, 2'021, 2'021}),
         "hidden outer judge still prepares child conditions, destination "
         "timer, offset, then source timer");

  state.accessOrder.clear();
  state.booleanResult.value = false;
  const auto childHidden =
      evaluate(renderer, runtime, model, resources, state, 2, 2'000);
  expect(childHidden.submitReady && childHidden.submitReady->commands.empty() &&
             state.accessOrder == std::vector<int>({1'010, 2'021, 2'021}),
         "false first child condition skips later condition, timer, offset, "
         "but still selects the nested image source frame");

  state.accessOrder.clear();
  state.judgeResult.supported = false;
  model.model.destinations.front().presentation.conditions = {999};
  const auto optionHidden =
      evaluate(renderer, runtime, model, resources, state, 3, 3'000);
  expect(optionHidden.submitReady &&
             optionHidden.submitReady->commands.empty() &&
             optionHidden.diagnostics.empty() && state.accessOrder.empty(),
         "false configured option removes Judge before state and child "
         "preparation");
}

void testCriticalJudgeRequiresSupportedState() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  SkinJudgeObject judge;
  judge.grades.resize(7);
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "judge",
                          .payload = std::move(judge),
                          .authoredOrdinal = 1,
                          .critical = true}};
  model.model.destinations = {destination(1, 70, 0.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(!result.submitReady &&
             hasDiagnostic(result, "skin.renderer.judge.state"),
         "unsupported critical judge state discards the frame");
}

SkinSpriteFrames singleFrameSprite(SkinResourceId resource) {
  return {.resource = resource, .frames = {{.x = 0, .y = 0, .w = 10, .h = 10}}};
}

SkinNoteObject gameplayNoteObject(FakeResources &resources,
                                  std::size_t groupCount = 1) {
  SkinNoteObject note;
  SkinLaneNotePresentation lane;
  lane.authoredLane = 0;
  lane.laneDestination = {
      .x = 100.0, .y = 200.0, .width = 40.0, .height = 300.0};
  lane.authoredNoteHeight = 10.0;
  for (int kind = static_cast<int>(SkinNoteVisualKind::Normal);
       kind <= static_cast<int>(SkinNoteVisualKind::HcnReactive); ++kind) {
    const auto visualKind = static_cast<SkinNoteVisualKind>(kind);
    const SkinResourceId resource = 100 + static_cast<SkinResourceId>(kind);
    const auto sprite = singleFrameSprite(resource);
    resources.addImage(resource, sprite.frames.front());
    lane.visuals.emplace(visualKind, sprite);
  }
  note.lanes.push_back(std::move(lane));

  for (int kind = static_cast<int>(SkinNoteLineKind::Group);
       kind <= static_cast<int>(SkinNoteLineKind::Time); ++kind) {
    for (std::size_t group = 0; group < groupCount; ++group) {
      const SkinResourceId resource =
          200 + static_cast<SkinResourceId>(kind) + group * 10;
      auto sprite = singleFrameSprite(resource);
      resources.addImage(resource, sprite.frames.front());
      SkinDestinationBody lineDestination;
      lineDestination.loop = -1;
      lineDestination.frames = {
          {.timeMillis = 0,
           .x = 50.0 + static_cast<double>(group) * 100.0,
           .y = 60.0,
           .width = 80.0,
           .height = 4.0,
           .clip = SkinSourceRect{.x = 60, .y = 61, .w = 1, .h = 1}}};
      note.lines.push_back(
          {.kind = static_cast<SkinNoteLineKind>(kind),
           .sprite = std::move(sprite),
           .laneGroupDestination = {.x = 50.0 +
                                         static_cast<double>(group) * 100.0,
                                    .y = 60.0,
                                    .width = 80.0,
                                    .height = 4.0},
           .destination = std::move(lineDestination)});
    }
  }
  return note;
}

void testNonvisualDrawsStillSetFontBlend() {
  for (const int kind : {0, 1, 2}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    resources.addImage(1, {.x = 0, .y = 0, .w = 10, .h = 10});
    resources.addTextAtlas(3, avAtlas());
    FakeState state;
    state.gaugeResult = {.supported = true, .value = 40.0, .gaugeType = 0,
                         .minimum = 0.0, .maximum = 100.0, .border = 20.0};
    ValidatedBeatorajaSkinModel model;
    SkinObjectDefinition special{.id = 2, .authoredName = "direct-draw",
                                  .authoredOrdinal = 2, .critical = true};
    if (kind == 1) {
      special.payload = gaugeObject(resources, SkinGaugeAnimationType::Increase);
    } else if (kind == 2) {
      resources.addImage(2, {.x = 0, .y = 0, .w = 10, .h = 10});
      SkinGraphObject graph;
      graph.fill = singleFrameSprite(2);
      graph.value = SkinFloatPropertyId{1};
      special.payload = graph;
      state.floatResult = {.value = 0.0, .supported = true};
      model.model.floatProperties.push_back(
          {.id = SkinFloatPropertyId{1},
           .domain = SkinFloatPropertyDomain::Rate,
           .source = SkinBuiltinPropertySelector{102}});
    } else {
      special.payload = gameplayNoteObject(resources);
    }
    model.model.objects = {imageObject(1, 1, true), std::move(special),
                           textObject(3, true)};
    model.model.booleanProperties.push_back(
        {.id = SkinBooleanPropertyId{1}, .source = runtime.falseCallback()});
    auto image = destination(1, 10, 10.0);
    image.presentation.blend = SkinBlendMode::Additive;
    auto direct = destination(2, 20, 20.0);
    if (kind == 1) direct.presentation.frames.front().rgba[3] = 0;
    auto text = destination(3, 30, 60.0);
    text.presentation.blend = SkinBlendMode::Additive;
    model.model.destinations = {image, direct, text};
    for (const bool hidden : {false, true}) {
      if (hidden) {
        model.model.destinations[1].presentation.drawCondition =
            SkinBooleanPropertyId{1};
      }
      const auto result = evaluate(
          renderer, runtime, model, resources, state, hidden ? 2 : 1, 0,
          nullptr, std::nullopt, nullptr, 1, false, nullptr, nullptr, nullptr,
          SkinSafetyPolicy{SkinSafetyLevel::BeatorajaCompatibility});
      const SkinGlyphRunCommand *run = nullptr;
      if (result.submitReady) {
        for (const auto &command : result.submitReady->commands) {
          if (command.sourceObject == 3) {
            run = std::get_if<SkinGlyphRunCommand>(&command.payload);
          }
        }
      }
      expect(run && run->state.blend == (hidden ? SkinBlendMode::Additive
                                               : SkinBlendMode::Normal),
             "drawn empty lane, zero-alpha gauge and zero-rate graph set blend; hidden "
             "ones leave preceding image blend intact");
    }
  }
}

void testFiveKeySkinsTranslateChartLanesForNotesAndGhosts() {
  // The literal maps are skin-array order, not scratch-first input order.
  // Omitting translation rejects 5K scratches and misplaces DP's second side.
  for (const auto &[type, chartLanes] :
       std::vector<std::pair<int, std::vector<int>>>{
           {1, {0, 1, 2, 3, 4, 7}},
           {3, {0, 1, 2, 3, 4, 7, 8, 9, 10, 11, 12, 15}},
           {0, {0, 1, 2, 3, 4, 5, 6, 7}},
           {2, {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}}}) {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    auto note = gameplayNoteObject(resources);
    const auto prototype = note.lanes.front();
    note.lines.clear();
    note.lanes.clear();
    for (std::size_t i = 0; i < chartLanes.size(); ++i) {
      auto lane = prototype;
      lane.authoredLane = static_cast<int>(i);
      lane.laneDestination.x = 50.0 * i;
      note.lanes.push_back(std::move(lane));
    }
    ValidatedBeatorajaSkinModel model;
    model.model.header.type = type;
    model.model.objects = {{.id = 1, .authoredName = "compact-lanes",
                            .payload = note, .authoredOrdinal = 1,
                            .critical = true}};
    auto presented = destination(1, 1, 0.0);
    presented.presentation.frames.clear();
    model.model.destinations = {std::move(presented)};
    std::uint64_t serial = 0;
    for (std::size_t i = 0; i < chartLanes.size(); ++i) {
      for (const auto kind : {SkinProjectedNoteKind::Normal,
                              SkinProjectedNoteKind::Invisible,
                              SkinProjectedNoteKind::Mine}) {
        state.notes = {{.visualId = 1, .lane = chartLanes[i], .kind = kind,
                        .authoredYDisplacement = 30.0}};
        state.longNotes.clear();
        const auto result = evaluate(renderer, runtime, model, resources,
                                     state, ++serial);
        expect(result.submitReady && result.submitReady->commands.size() == 1,
               "every chart lane renders in the compact skin array");
        if (result.submitReady && result.submitReady->commands.size() == 1) {
          const auto &quad = std::get<SkinTexturedQuadCommand>(
              result.submitReady->commands.front().payload);
          expect(quad.vertices[0].x == static_cast<float>(50 * i),
                 "normal, hidden and mine notes use the correct authored lane");
        }
        expect(result.syntheticReplayGhostGeometry &&
                   result.syntheticReplayGhostGeometry->lanes.size() == chartLanes.size(),
               "skin publishes replay geometry for all lanes");
        if (result.syntheticReplayGhostGeometry &&
            result.syntheticReplayGhostGeometry->lanes.size() == chartLanes.size()) {
          const auto &ghost = result.syntheticReplayGhostGeometry->lanes[i];
          expect(ghost.lane == chartLanes[i] && ghost.normalNote.x == 50.0 * i,
                 "replay geometry maps authored lanes back to chart identities");
        }
      }
      state.notes.clear();
      for (const auto mode : {SkinProjectedLongNoteMode::LN,
                              SkinProjectedLongNoteMode::CN,
                              SkinProjectedLongNoteMode::HCN}) {
        state.longNotes = {{.headVisualId = 2, .tailVisualId = 3,
                            .lane = chartLanes[i], .mode = mode,
                            .headAuthoredYDisplacement = 30.0,
                            .tailAuthoredYDisplacement = 100.0}};
        const auto result = evaluate(renderer, runtime, model, resources,
                                     state, ++serial);
        expect(result.submitReady && !result.submitReady->commands.empty(),
               "long notes and backspins render in every mapped lane");
        if (result.submitReady) {
          for (const auto &command : result.submitReady->commands) {
            expect(std::get<SkinTexturedQuadCommand>(command.payload).vertices[0].x ==
                       static_cast<float>(50 * i),
                   "long-note bodies and caps stay in their authored lane");
          }
        }
      }
    }
  }
}

void testNoteLongNoteAndLineCommandsPreserveMergedProjectionOrder() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.notes = {
      {.visualId = 10,
       .lane = 0,
       .kind = SkinProjectedNoteKind::Normal,
       .authoredYDisplacement = 30.0,
       .judged = false,
       .submissionOrdinal = 2},
      {.visualId = 11,
       .lane = 0,
       .kind = SkinProjectedNoteKind::Invisible,
       .authoredYDisplacement = 50.0,
       .judged = false,
       .submissionOrdinal = 4},
      {.visualId = 12,
       .lane = 0,
       .kind = SkinProjectedNoteKind::Mine,
       .authoredYDisplacement = 80.0,
       .judged = false,
       .submissionOrdinal = 7},
      {.visualId = 13,
       .lane = 0,
       .kind = SkinProjectedNoteKind::Normal,
       .authoredYDisplacement = 90.0,
       .judged = true,
       .submissionOrdinal = 9},
  };
  state.longNotes = {
      {.headVisualId = 20,
       .tailVisualId = 21,
       .lane = 0,
       .mode = SkinProjectedLongNoteMode::LN,
       .headAuthoredYDisplacement = 40.0,
       .tailAuthoredYDisplacement = 100.0,
       .active = false,
       .submissionOrdinal = 3},
      {.headVisualId = 22,
       .tailVisualId = 23,
       .lane = 0,
       .mode = SkinProjectedLongNoteMode::CN,
       .headAuthoredYDisplacement = 70.0,
       .tailAuthoredYDisplacement = 140.0,
       .active = true,
       .submissionOrdinal = 6},
      {.headVisualId = 24,
       .tailVisualId = 25,
       .lane = 0,
       .mode = SkinProjectedLongNoteMode::HCN,
       .headAuthoredYDisplacement = 90.0,
       .tailAuthoredYDisplacement = 160.0,
       .reactive = true,
       .submissionOrdinal = 8},
  };
  state.lines = {
      {.timelineVisualId = 0,
       .kind = SkinProjectedLineKind::Group,
       .authoredYDisplacement = 20.0,
       .submissionOrdinal = 1},
      {.timelineVisualId = 0,
       .kind = SkinProjectedLineKind::Bpm,
       .authoredYDisplacement = 60.0,
       .submissionOrdinal = 5},
      {.timelineVisualId = 0,
       .kind = SkinProjectedLineKind::Stop,
       .authoredYDisplacement = 100.0,
       .submissionOrdinal = 10},
      {.timelineVisualId = 0,
       .kind = SkinProjectedLineKind::Time,
       .authoredYDisplacement = 120.0,
       .submissionOrdinal = 11},
  };

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "notes",
                          .payload = gameplayNoteObject(resources),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 77, 0.0);
  presented.presentation.offsetIds = {7};
  // JsonPlaySkinObjectLoader builds SkinNote's drawable lane geometry from
  // note.dst. The containing destination may intentionally omit dst frames,
  // as simple-play-simple does for its `notes` entry.
  presented.presentation.frames.clear();
  model.model.destinations = {std::move(presented)};
  BeatorajaSkinConfiguration configuration;
  configuration.offsetsById.emplace(
      7, ConfigOffset{.x = 3, .y = 4, .w = 5, .h = 6});

  const auto result = evaluate(renderer, runtime, model, resources, state, 1, 0,
                               &configuration);
  expect(result.submitReady && result.submitReady->commands.size() == 16,
         "merged note projection emits every line, note, body, and cap");
  if (!result.submitReady || result.submitReady->commands.size() != 16) {
    return;
  }
  const std::vector<SkinResourceId> expectedResources = {
      200, 100, 107, 105, 102, 201, 106, 104,
      105, 101, 112, 108, 109, 100, 202, 203};
  std::vector<SkinResourceId> actualResources;
  for (const auto &command : result.submitReady->commands) {
    actualResources.push_back(
        std::get<SkinTexturedQuadCommand>(command.payload).resource);
  }
  expect(actualResources == expectedResources,
         "projection merge and pinned long-note body/cap order are exact");
  const auto marked = evaluate(renderer, runtime, model, resources, state, 2,
                               0, &configuration, std::nullopt, nullptr, 1,
                               true);
  expect(marked.submitReady && marked.submitReady->commands.size() == 16 &&
             std::get<SkinTexturedQuadCommand>(
                 marked.submitReady->commands[13].payload)
                     .resource == 103,
         "Mark Processed Note selects the processed visual only for judged "
         "normal notes");
  expect(std::ranges::all_of(result.submitReady->commands,
                             [](const SkinDrawCommand &command) {
                               return command.authoredOrdinal == 77;
                             }),
         "all projected commands retain their containing destination order");
  expect(std::ranges::all_of(
             result.submitReady->commands,
             [](const SkinDrawCommand &command) {
               const auto &quad =
                   std::get<SkinTexturedQuadCommand>(command.payload);
               const bool timelineLine = quad.resource >= 200;
               return quad.state.scissor &&
                      quad.state.scissor->x ==
                          (timelineLine ? 50.0 : 100.0) &&
                      quad.state.scissor->y == 220.0 &&
                      quad.state.scissor->width ==
                          (timelineLine ? 80.0 : 40.0) &&
                      quad.state.scissor->height == 300.0;
             }),
         "projected notes, long notes, and timeline lines default to the "
         "authored play-area scissor");

  const auto &normal = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  const auto &invisible = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[4].payload);
  expect(normal.vertices[0].x == 103.0F && normal.vertices[0].y == 486.0F &&
             normal.vertices[2].x == 148.0F && normal.vertices[2].y == 470.0F,
         "normal note composes wrapper x/y/width/height offsets");
  expect(invisible.vertices[0].x == 100.0F &&
             invisible.vertices[0].y == 470.0F &&
             invisible.vertices[2].x == 140.0F &&
             invisible.vertices[2].y == 460.0F,
         "invisible notes preserve pinned offset-free lane geometry");
  const auto &groupLine = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands.front().payload);
  expect(groupLine.vertices[0].x == 50.0F && groupLine.vertices[0].y == 640.0F,
         "timeline displacement offsets its nested line destination only");
}

void testLiveScrollUnitsUseSkinLaneHeightAndHispeed() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.notes = {{.visualId = 10,
                  .lane = 0,
                  .kind = SkinProjectedNoteKind::Normal,
                  .authoredYDisplacement = 0.0,
                  .submissionOrdinal = 1}};
  state.lines = {{.timelineVisualId = 20,
                  .kind = SkinProjectedLineKind::Group,
                  .authoredYDisplacement = 0.0,
                  .submissionOrdinal = 2}};

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "skin-scroll-units",
                          .payload = gameplayNoteObject(resources),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 1, 0.0);
  presented.presentation.frames.clear();
  model.model.destinations = {std::move(presented)};

  const auto legacy = evaluate(renderer, runtime, model, resources, state);
  state.notes.front().scrollSpeed = 2.0;
  state.notes.front().authoredYDisplacement = 0.25;
  state.lines.front().scrollSpeed = 2.0;
  state.lines.front().authoredYDisplacement = 0.25;
  state.longNotes = {{.headVisualId = 30,
                      .tailVisualId = 31,
                      .lane = 0,
                      .mode = SkinProjectedLongNoteMode::CN,
                      .scrollSpeed = 2.0,
                      .headAuthoredYDisplacement = 0.25,
                      .tailAuthoredYDisplacement = 0.5,
                      .submissionOrdinal = 3}};
  const auto scaled = evaluate(renderer, runtime, model, resources, state, 2);

  const auto vertexY = [](const SkinFrameEvaluationResult &result,
                          SkinResourceId resource) -> std::optional<float> {
    if (!result.submitReady) {
      return std::nullopt;
    }
    for (const auto &command : result.submitReady->commands) {
      const auto &quad = std::get<SkinTexturedQuadCommand>(command.payload);
      if (quad.resource == resource) {
        return quad.vertices[0].y;
      }
    }
    return std::nullopt;
  };
  const auto legacyNoteY = vertexY(legacy, 100);
  const auto legacyLineY = vertexY(legacy, 200);
  const auto scaledNoteY = vertexY(scaled, 100);
  const auto scaledLineY = vertexY(scaled, 200);
  const auto longBodyY = vertexY(
      scaled, 100 + static_cast<SkinResourceId>(SkinNoteVisualKind::LnBodyInactive));
  // Beatoraja LaneRenderer uses (note.dst lane height * hispeed) as rxhs.
  // A 0.25 scroll delta with a 300px lane and hispeed 2 must therefore travel
  // 150 authored pixels for both notes and measure lines.
  expect(legacyNoteY && scaledNoteY &&
             *legacyNoteY - *scaledNoteY == 150.0F,
         "live note scroll units are scaled by the skin lane height and hispeed");
  expect(legacyLineY && scaledLineY &&
             *legacyLineY - *scaledLineY == 150.0F,
         "live measure-line scroll units are scaled by the skin lane height and hispeed");
  expect(scaled.submitReady && scaled.submitReady->commands.size() == 5 &&
             longBodyY.has_value(),
         "long-note extent uses the same skin lane height and hispeed");
}

void testLiftUsesPinnedSharedLaneOriginAndScrollHeight() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.laneCoverResult = {.supported = true,
                           .liftEnabled = true,
                           .lift = 0.25};
  state.notes = {{.visualId = 10,
                  .lane = 0,
                  .kind = SkinProjectedNoteKind::Normal,
                  .scrollSpeed = 1.0,
                  .authoredYDisplacement = 0.5,
                  .submissionOrdinal = 1}};

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "lift-scroll-units",
                          .payload = gameplayNoteObject(resources),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 1, 0.0);
  presented.presentation.frames.clear();
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "Lift test emits its projected normal note");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &note =
      std::get<SkinTexturedQuadCommand>(result.submitReady->commands[0].payload);
  expect(note.vertices[0].y == 332.5F && note.vertices[2].y == 322.5F,
         "Lift raises LaneRenderer's shared origin and shortens its scroll "
         "height before applying Hi-Speed");
}

void testPmsDst2DescentUsesNormalSpriteAndNoHispeed() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.laneCoverResult = {.supported = true,
                           .liftEnabled = true,
                           .lift = 0.25};
  state.notes = {{.visualId = 10,
                  .lane = 0,
                  .kind = SkinProjectedNoteKind::Normal,
                  .scrollSpeed = 8.0,
                  .authoredYDisplacement = 0.5,
                  .pmsPoorYDisplacement = -25.0,
                  .judged = true,
                  .submissionOrdinal = 1}};

  auto note = gameplayNoteObject(resources);
  note.lanes.front().secondaryDestinationY = -20;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "pms-dst2",
                          .payload = std::move(note),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 1, 0.0);
  presented.presentation.frames.clear();
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state, 1,
                               0, nullptr, std::nullopt, nullptr, 1, true);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "PMS dst2 descent emits its past normal note");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &draw =
      std::get<SkinTexturedQuadCommand>(result.submitReady->commands[0].payload);
  expect(draw.resource == 100 && draw.vertices[0].y == 470.0F &&
             draw.vertices[2].y == 460.0F,
         "PMS dst2 keeps the normal sprite and applies its raw no-speed "
         "descent below the Lift-adjusted judgement origin");
}

void testEveryLongNoteBodyStateUsesItsDistinctVisualRole() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  const auto addLongNote = [&](SkinProjectedLongNoteMode mode, bool active,
                               bool damaged, bool reactive,
                               std::uint32_t ordinal) {
    state.longNotes.push_back(
        {.headVisualId = ordinal * 2,
         .tailVisualId = ordinal * 2 + 1,
         .lane = 0,
         .mode = mode,
         .headAuthoredYDisplacement = ordinal * 20.0,
         .tailAuthoredYDisplacement = ordinal * 20.0 + 40.0,
         .active = active,
         .damaged = damaged,
         .reactive = reactive,
         .submissionOrdinal = ordinal});
  };
  addLongNote(SkinProjectedLongNoteMode::LN, true, false, false, 1);
  addLongNote(SkinProjectedLongNoteMode::CN, false, false, false, 2);
  addLongNote(SkinProjectedLongNoteMode::HCN, false, false, false, 3);
  addLongNote(SkinProjectedLongNoteMode::HCN, true, false, false, 4);
  addLongNote(SkinProjectedLongNoteMode::HCN, false, true, false, 5);
  addLongNote(SkinProjectedLongNoteMode::HCN, false, false, true, 6);

  auto note = gameplayNoteObject(resources);
  note.hcnBodySlotLayout = SkinHcnBodySlotLayout::Modern;
  const auto setAuthoredSlot = [&](SkinNoteVisualKind kind, int slot) {
    std::visit(
        [slot](auto &visual) { visual.authoredNoteSlot = slot; },
        note.lanes.front().visuals.at(kind));
  };
  setAuthoredSlot(SkinNoteVisualKind::LnEnd, 0);
  setAuthoredSlot(SkinNoteVisualKind::LnStart, 1);
  setAuthoredSlot(SkinNoteVisualKind::LnBodyActive, 2);
  setAuthoredSlot(SkinNoteVisualKind::LnBodyInactive, 3);
  setAuthoredSlot(SkinNoteVisualKind::HcnEnd, 4);
  setAuthoredSlot(SkinNoteVisualKind::HcnStart, 5);
  setAuthoredSlot(SkinNoteVisualKind::HcnBodyActive, 6);
  setAuthoredSlot(SkinNoteVisualKind::HcnBodyInactive, 7);
  setAuthoredSlot(SkinNoteVisualKind::HcnDamage, 9);
  setAuthoredSlot(SkinNoteVisualKind::HcnReactive, 8);
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "long-note-roles",
                          .payload = std::move(note),
                          .authoredOrdinal = 1,
                          .critical = true}};
  model.model.destinations = {destination(1, 88, 0.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 17,
         "all long-note modes and states emit pinned body/cap counts");
  if (!result.submitReady || result.submitReady->commands.size() != 17) {
    return;
  }
  const std::vector<SkinResourceId> expectedResources = {
      106, 105, 107, 104, 105, 111, 108, 109, 110,
      108, 109, 112, 108, 109, 113, 108, 109};
  std::vector<SkinResourceId> actualResources;
  std::vector<int> actualSlots;
  for (const auto &command : result.submitReady->commands) {
    actualResources.push_back(
        std::get<SkinTexturedQuadCommand>(command.payload).resource);
    actualSlots.push_back(command.longNoteSlotForTesting);
  }
  expect(actualResources == expectedResources,
         "LN active/inactive and HCN inactive/active/damage/reactive roles "
         "remain distinct");
  const std::vector<int> expectedSlots = {
      2, 1, 3, 0, 1, 7, 4, 5, 6, 4, 5, 9, 4, 5, 8, 4, 5};
  expect(actualSlots == expectedSlots,
         "modern long-note draw commands retain pinned Beatoraja slots");

  auto &legacyNote =
      std::get<SkinNoteObject>(model.model.objects.front().payload);
  legacyNote.hcnBodySlotLayout = SkinHcnBodySlotLayout::Legacy;
  std::visit([](auto &visual) { visual.authoredNoteSlot = 8; },
             legacyNote.lanes.front().visuals.at(
                 SkinNoteVisualKind::HcnDamage));
  std::visit([](auto &visual) { visual.authoredNoteSlot = 9; },
             legacyNote.lanes.front().visuals.at(
                 SkinNoteVisualKind::HcnReactive));
  const auto legacyResult = evaluate(renderer, runtime, model, resources, state, 2);
  std::vector<int> legacySlots;
  if (legacyResult.submitReady) {
    for (const auto &command : legacyResult.submitReady->commands) {
      legacySlots.push_back(command.longNoteSlotForTesting);
    }
  }
  expect(legacySlots == expectedSlots,
         "legacy long-note draw commands retain pinned Beatoraja slots");

  auto &legacyLane = legacyNote.lanes.front();
  std::swap(legacyLane.visuals.at(SkinNoteVisualKind::HcnDamage),
            legacyLane.visuals.at(SkinNoteVisualKind::HcnReactive));
  const auto swappedResult =
      evaluate(renderer, runtime, model, resources, state, 3);
  std::vector<int> swappedSlots;
  if (swappedResult.submitReady) {
    for (const auto &command : swappedResult.submitReady->commands) {
      swappedSlots.push_back(command.longNoteSlotForTesting);
    }
  }
  expect(swappedSlots != expectedSlots,
         "observed long-note slots follow swapped authored visuals rather "
         "than semantic renderer intent");
}

void testProjectedLineEmitsEveryLaneGroupAndIgnoresNestedClip() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.lines = {
      {.timelineVisualId = 400,
       .kind = SkinProjectedLineKind::Group,
       .authoredYDisplacement = 10.0,
       .submissionOrdinal = 1},
      {.timelineVisualId = 401,
       .kind = SkinProjectedLineKind::Bpm,
       .authoredYDisplacement = 20.0,
       .submissionOrdinal = 2},
      {.timelineVisualId = 402,
       .kind = SkinProjectedLineKind::Stop,
       .authoredYDisplacement = 30.0,
       .submissionOrdinal = 3},
      {.timelineVisualId = 403,
       .kind = SkinProjectedLineKind::Time,
       .authoredYDisplacement = 40.0,
       .submissionOrdinal = 4},
  };
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "two-group-lines",
                          .payload = gameplayNoteObject(resources, 2),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 95, 0.0);
  presented.presentation.frames.front().clip =
      SkinSourceRect{.x = 20, .y = 30, .w = 500, .h = 400};
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 8,
         "each projected timeline event emits all lane-group presentations");
  if (!result.submitReady || result.submitReady->commands.size() != 8) {
    return;
  }
  const std::vector<SkinResourceId> expectedResources = {200, 210, 201, 211,
                                                         202, 212, 203, 213};
  std::vector<SkinResourceId> actualResources;
  for (const auto &command : result.submitReady->commands) {
    const auto &quad = std::get<SkinTexturedQuadCommand>(command.payload);
    actualResources.push_back(quad.resource);
    expect(quad.state.scissor && quad.state.scissor->x ==
                                       (quad.resource >= 210 ? 150.0 : 50.0) &&
               quad.state.scissor->y == 290.0 && quad.state.scissor->width == 80.0 &&
               quad.state.scissor->height == 230.0,
           "timeline lines intersect their group play area with the outer "
           "Note clip while nested line clips remain inert");
  }
  expect(actualResources == expectedResources,
         "line groups remain increasing inside each projected kind");

  auto &note = std::get<SkinNoteObject>(model.model.objects.front().payload);
  note.lines[3].sprite.reset();
  state.lines = {{.timelineVisualId = 404,
                  .kind = SkinProjectedLineKind::Bpm,
                  .submissionOrdinal = 1}};
  const auto sparse = evaluate(renderer, runtime, model, resources, state, 2);
  expect(!sparse.submitReady &&
             hasDiagnostic(sparse, "skin.renderer.note.line"),
         "a projected sparse line hole fails the critical note atomically");
}

void testSynthesizedNoteFallbacksHonorMarkProcessedNote() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.notes = {
      {.lane = 0,
       .kind = SkinProjectedNoteKind::Normal,
       .submissionOrdinal = 1},
      {.lane = 0,
       .kind = SkinProjectedNoteKind::Invisible,
       .submissionOrdinal = 2},
      {.lane = 0, .kind = SkinProjectedNoteKind::Mine, .submissionOrdinal = 3},
      {.lane = 0,
       .kind = SkinProjectedNoteKind::Normal,
       .judged = true,
       .submissionOrdinal = 4},
  };

  SkinNoteObject note = gameplayNoteObject(resources);
  for (auto &[kind, visual] : note.lanes.front().visuals) {
    visual = SkinSynthesizedNoteVisual{.kind = kind};
  }
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "fallback-notes",
                          .payload = std::move(note),
                          .authoredOrdinal = 1,
                          .critical = true}};
  model.model.destinations = {destination(1, 89, 0.0)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 11,
         "the default source option keeps judged notes on their normal visual");
  if (!result.submitReady || result.submitReady->commands.size() != 11) {
    return;
  }
  const auto &normal =
      std::get<SkinPrimitiveCommand>(result.submitReady->commands[0].payload);
  const auto &hiddenOuterBottom =
      std::get<SkinPrimitiveCommand>(result.submitReady->commands[1].payload);
  const auto &hiddenInnerBottom =
      std::get<SkinPrimitiveCommand>(result.submitReady->commands[5].payload);
  const auto &mine =
      std::get<SkinPrimitiveCommand>(result.submitReady->commands[9].payload);
  expect(normal.kind == SkinPrimitiveKind::SolidQuad &&
             normal.vertices.size() == 4 &&
             normal.vertices.front().rgba == 0xffffffffU &&
             hiddenOuterBottom.kind == SkinPrimitiveKind::SolidQuad &&
             hiddenOuterBottom.vertices.size() == 4 &&
             hiddenOuterBottom.vertices.front().rgba == 0xff007fffU &&
             hiddenInnerBottom.vertices.size() == 4 &&
             mine.vertices.front().rgba == 0xff0000ffU,
         "non-processed fallback shapes retain their explicit colors");
  const auto marked = evaluate(renderer, runtime, model, resources, state, 2,
                               0, nullptr, std::nullopt, nullptr, 1, true);
  expect(marked.submitReady && marked.submitReady->commands.size() == 18,
         "a marked processed note synthesizes Beatoraja's cyan double outline");
  if (marked.submitReady && marked.submitReady->commands.size() == 18) {
    const auto &processedOuter = std::get<SkinPrimitiveCommand>(
        marked.submitReady->commands[10].payload);
    expect(processedOuter.vertices.front().rgba == 0xffffff00U,
           "the processed-note fallback keeps Beatoraja's cyan color");
  }
  expect(hiddenOuterBottom.vertices[0].x == 100.0F &&
             hiddenOuterBottom.vertices[0].y == 520.0F &&
             hiddenOuterBottom.vertices[2].x == 140.0F &&
             hiddenOuterBottom.vertices[2].y == 518.75F &&
             hiddenInnerBottom.vertices[0].x == 101.25F &&
             hiddenInnerBottom.vertices[0].y == 518.75F,
         "double-outline fallback scales its 32x8 source-pixel thickness");
}

void testHiddenAndLiftCoversApplyDisappearLineClipping() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  auto hiddenSprite = singleFrameSprite(300);
  auto liftSprite = singleFrameSprite(301);
  resources.addImage(300, hiddenSprite.frames.front());
  resources.addImage(301, liftSprite.frames.front());

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {
      {.id = 1,
       .authoredName = "hidden-cover",
       .payload = SkinCoverObject{.kind = SkinCoverKind::Hidden,
                                  .sprite = std::move(hiddenSprite),
                                  .disappearLine = 150.0,
                                  .disappearLineLinksLift = true},
       .authoredOrdinal = 1,
       .critical = true},
      {.id = 2,
       .authoredName = "lift-cover",
       .payload = SkinCoverObject{.kind = SkinCoverKind::Lift,
                                  .sprite = std::move(liftSprite),
                                  .disappearLine = 150.0,
                                  .disappearLineLinksLift = false},
       .authoredOrdinal = 2,
       .critical = true}};
  auto hiddenDestination = destination(1, 90, 100.0);
  hiddenDestination.presentation.frames.front().y = 100.0;
  hiddenDestination.presentation.frames.front().width = 100.0;
  hiddenDestination.presentation.frames.front().height = 100.0;
  hiddenDestination.presentation.offsetIds = {3, 5};
  auto liftDestination = destination(2, 91, 300.0);
  liftDestination.presentation.frames.front().y = 100.0;
  liftDestination.presentation.frames.front().width = 100.0;
  liftDestination.presentation.frames.front().height = 100.0;
  liftDestination.presentation.offsetIds = {3};
  model.model.destinations = {std::move(hiddenDestination),
                              std::move(liftDestination)};
  BeatorajaSkinConfiguration configuration;
  configuration.offsetsById.emplace(3, ConfigOffset{.y = 100});
  configuration.offsetsById.emplace(5, ConfigOffset{.y = 200});
  state.offsets.emplace(
      3, SkinPropertyLookup<SkinRuntimeOffset>{.value = {.y = 10.5},
                                                .supported = true});
  state.offsets.emplace(
      5, SkinPropertyLookup<SkinRuntimeOffset>{.value = {.y = 20.25},
                                                .supported = true});

  const auto result = evaluate(renderer, runtime, model, resources, state, 1, 0,
                               &configuration);
  expect(result.submitReady && result.submitReady->commands.size() == 2,
         "hidden and lift covers emit after disappear-line clipping");
  if (!result.submitReady || result.submitReady->commands.size() != 2) {
    return;
  }
  const auto &hidden = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[0].payload);
  const auto &lift = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands[1].payload);
  expect(hidden.state.scissor && hidden.state.scissor->x == 100.0 &&
             hidden.state.scissor->y == 489.25 &&
             hidden.state.scissor->width == 100.0 &&
             hidden.state.scissor->height == 70.25,
         "hidden cover uses the fractional runtime Lift offset after the "
         "configured offset is installed");
  expect(lift.state.scissor && lift.state.scissor->x == 300.0 &&
             lift.state.scissor->y == 509.5 &&
             lift.state.scissor->width == 100.0 &&
             lift.state.scissor->height == 60.5,
         "lift cover applies the same fractional runtime Lift offset");
}

void testUnclippedCoverUsesProjectedSkinResolutionScissor() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  auto sprite = singleFrameSprite(303);
  resources.addImage(303, sprite.frames.front());

  ValidatedBeatorajaSkinModel model;
  model.model.objects = {
      {.id = 1,
       .authoredName = "unclipped-cover",
       .payload = SkinCoverObject{.kind = SkinCoverKind::Hidden,
                                  .sprite = std::move(sprite)},
       .authoredOrdinal = 1,
       .critical = true}};
  auto coverDestination = destination(1, 1, 0.0);
  coverDestination.presentation.frames.front().y = 0.0;
  coverDestination.presentation.frames.front().width = 160.0;
  coverDestination.presentation.frames.front().height = 90.0;
  model.model.destinations = {std::move(coverDestination)};

  const auto fittedViewport = evaluatePlaySkinViewport(
      {.width = 160.0, .height = 90.0},
      {.x = 0.0, .y = 0.0, .width = 120.0, .height = 90.0}, {});
  const auto result = evaluate(renderer, runtime, model, resources, state, 1,
                               0, nullptr, std::nullopt, nullptr, 1, false,
                               &fittedViewport);
  expect(result.submitReady && result.submitReady->commands.size() == 1,
         "unclipped cover remains renderable in a fitted skin viewport");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto &cover = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands.front().payload);
  expect(cover.state.scissor && cover.state.scissor->x == 0.0 &&
             cover.state.scissor->y == 11.25 &&
             cover.state.scissor->width == 120.0 &&
             cover.state.scissor->height == 67.5,
         "unclipped covers are scissored to the fitted skin resolution");
}

void testHiddenCoverStillSelectsSourceAfterRuntimeSuppression() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.booleanResult = {.value = false, .supported = true};
  state.timerResult = 0;
  auto sprite = singleFrameSprite(302);
  sprite.cycleMillis = 100;
  sprite.timer = SkinTimerPropertyId{1};
  resources.addImage(302, sprite.frames.front());

  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties = {
      {.id = SkinBooleanPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 41},
       .authoredOrdinal = 1}};
  model.model.timerProperties = {
      {.id = SkinTimerPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 42},
       .authoredOrdinal = 2}};
  model.model.objects = {
      {.id = 1,
       .authoredName = "hidden-cover-prepare",
       .payload = SkinCoverObject{.kind = SkinCoverKind::Lift,
                                  .sprite = std::move(sprite),
                                  .disappearLine = -1.0,
                                  .disappearLineLinksLift = false},
       .authoredOrdinal = 1,
       .critical = true}};
  auto presented = destination(1, 97, 100.0);
  presented.presentation.conditions = {SkinBooleanPropertyId{1}};
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.empty() &&
             state.accessOrder == std::vector<int>({1'041, 2'042, 2'042}),
         "runtime-hidden cover still probes and reads its animated source");
}

void testBgaEmitsOneRoleFreePreStretchCommand() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "bga",
                          .payload = SkinBgaObject{},
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 92, 123.0);
  presented.presentation.frames.front().y = 45.0;
  presented.presentation.frames.front().width = 640.0;
  presented.presentation.frames.front().height = 360.0;
  presented.presentation.frames.front().rgba = {1, 2, 3, 4};
  presented.presentation.stretch = SkinStretchMode::KeepAspectRatioFitInner;
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  expect(result.submitReady && result.submitReady->commands.size() == 1 &&
             result.submitReady->adjacentBatches.size() == 1,
         "BGA emits exactly one unbatchable compositor command");
  if (!result.submitReady || result.submitReady->commands.size() != 1) {
    return;
  }
  const auto *bga = std::get_if<SkinBgaCommand>(
      &result.submitReady->commands.front().payload);
  expect(bga && bga->authoredOrdinal == 92 &&
             bga->authoredGeometry.rect.x == 123.0 &&
             bga->authoredGeometry.rect.y == 45.0 &&
             bga->authoredGeometry.rect.width == 640.0 &&
             bga->authoredGeometry.rect.height == 360.0 &&
             bga->authoredGeometry.stretch ==
                 SkinStretchMode::KeepAspectRatioFitInner &&
             bga->viewport.valid,
         "BGA preserves evaluated authored geometry, stretch, and viewport");
}

void testTimersProbeThenReadAndTruncateMillisecondsIndependently() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.timerSequence = {0, 1'999};

  SkinSpriteFrames sprite;
  sprite.resource = 400;
  sprite.frames = {{.x = 0, .y = 0, .w = 10, .h = 10}};
  resources.addImage(400, sprite.frames.front());
  SkinImageObject image;
  image.orderedStates = {sprite};
  ValidatedBeatorajaSkinModel model;
  model.model.timerProperties = {
      {.id = SkinTimerPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 31},
       .authoredOrdinal = 1}};
  model.model.objects = {{.id = 1,
                          .authoredName = "two-call-timer",
                          .payload = std::move(image),
                          .authoredOrdinal = 1,
                          .critical = true}};
  SkinDestinationBody body;
  body.loop = -1;
  body.timer = SkinTimerPropertyId{1};
  body.authoredOrdinal = 93;
  body.frames = {
      {.timeMillis = 0, .x = 10.0, .y = 20.0, .width = 30.0, .height = 40.0},
      {.timeMillis = 1, .x = 50.0, .y = 20.0, .width = 30.0, .height = 40.0}};
  model.model.destinations = {{.object = 1, .presentation = std::move(body)}};

  const auto result =
      evaluate(renderer, runtime, model, resources, state, 1, 2'000);
  expect(result.submitReady && result.submitReady->commands.size() == 1 &&
             state.timerCalls == 2,
         "destination timer performs an OFF probe and an independent read");
  if (!result.submitReady || result.submitReady->commands.empty()) {
    return;
  }
  const auto &quad = std::get<SkinTexturedQuadCommand>(
      result.submitReady->commands.front().payload);
  expect(quad.vertices[0].x == 50.0F,
         "timer subtraction truncates each microsecond value to milliseconds "
         "before subtraction");
}

void testTimerProbeOnKeepsIndependentSentinelValueReadActive() {
  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.timerSequence = {0, INT64_MIN};
    resources.addImage(401, {.x = 0, .y = 0, .w = 10, .h = 10});
    auto object = imageObject(1, 401, true);
    ValidatedBeatorajaSkinModel model;
    model.model.timerProperties = {
        {.id = SkinTimerPropertyId{1},
         .source = SkinBuiltinPropertySelector{.value = 32},
         .authoredOrdinal = 1}};
    model.model.objects = {std::move(object)};
    auto presented = destination(1, 98, 10.0);
    presented.presentation.timer = SkinTimerPropertyId{1};
    presented.presentation.loop = 0;
    presented.presentation.frames.push_back({.timeMillis = 100,
                                             .x = 110.0,
                                             .y = 20.0,
                                             .width = 40.0,
                                             .height = 30.0});
    model.model.destinations = {std::move(presented)};

    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady && result.submitReady->commands.size() == 1 &&
               state.timerCalls == 2,
           "ON destination timer uses its independent INT64_MIN value read");
  }

  {
    RuntimeHarness runtime;
    Skin2DRenderer renderer;
    FakeResources resources;
    FakeState state;
    state.timerSequence = {0, INT64_MIN};
    const std::vector<SkinSourceRect> frames{
        {.x = 0, .y = 0, .w = 10, .h = 10},
        {.x = 10, .y = 0, .w = 10, .h = 10}};
    resources.addImageAtlas(402, frames, 20, 10);
    auto object = imageObject(1, 402, true);
    auto &sprite =
        std::get<SkinImageObject>(object.payload).orderedStates.front();
    sprite.frames = frames;
    sprite.cycleMillis = 100;
    sprite.timer = SkinTimerPropertyId{1};
    ValidatedBeatorajaSkinModel model;
    model.model.timerProperties = {
        {.id = SkinTimerPropertyId{1},
         .source = SkinBuiltinPropertySelector{.value = 33},
         .authoredOrdinal = 1}};
    model.model.objects = {std::move(object)};
    model.model.destinations = {destination(1, 99, 10.0)};

    const auto result = evaluate(renderer, runtime, model, resources, state);
    expect(result.submitReady && result.submitReady->commands.size() == 1 &&
               state.timerCalls == 2 &&
               std::get<SkinTexturedQuadCommand>(
                   result.submitReady->commands.front().payload)
                       .vertices[0]
                       .u == 0.5F,
           "ON sprite timer uses its independent INT64_MIN value read");
  }
}

void testNoteExpansionUsesCapturedQuarterNotePhase() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.noteExpansionResult = {.supported = true,
                               .elapsedSinceQuarterNoteMillis = 9};
  state.notes = {
      {.lane = 0,
       .kind = SkinProjectedNoteKind::Normal,
       .submissionOrdinal = 1},
      {.lane = 0,
       .kind = SkinProjectedNoteKind::Invisible,
       .authoredYDisplacement = 30.0,
       .submissionOrdinal = 2},
  };
  state.longNotes = {{.lane = 0,
                      .mode = SkinProjectedLongNoteMode::CN,
                      .headAuthoredYDisplacement = 60.0,
                      .tailAuthoredYDisplacement = 120.0,
                      .submissionOrdinal = 3}};

  auto note = gameplayNoteObject(resources);
  note.expansionRatePercent = {150, 200};
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "expanded-notes",
                          .payload = std::move(note),
                          .authoredOrdinal = 1,
                          .critical = true}};
  model.model.destinations = {destination(1, 94, 0.0)};

  const auto expanded = evaluate(renderer, runtime, model, resources, state);
  expect(expanded.submitReady && expanded.submitReady->commands.size() == 5,
         "captured quarter-note phase expands notes and long-note chips");
  if (!expanded.submitReady || expanded.submitReady->commands.size() != 5) {
    return;
  }
  const auto &normal = std::get<SkinTexturedQuadCommand>(
      expanded.submitReady->commands[0].payload);
  const auto &invisible = std::get<SkinTexturedQuadCommand>(
      expanded.submitReady->commands[1].payload);
  const auto &longStart = std::get<SkinTexturedQuadCommand>(
      expanded.submitReady->commands[4].payload);
  expect(normal.vertices[0].x == 90.0F && normal.vertices[0].y == 525.0F &&
             normal.vertices[2].x == 150.0F && normal.vertices[2].y == 505.0F,
         "normal note reaches the authored expansion maximum at 9 ms");
  expect(invisible.vertices[0].x == 100.0F &&
             invisible.vertices[0].y == 490.0F &&
             invisible.vertices[2].x == 140.0F &&
             invisible.vertices[2].y == 480.0F,
         "invisible note ignores the expansion pulse");
  expect(longStart.vertices[0].x == 90.0F &&
             longStart.vertices[0].y == 465.0F &&
             longStart.vertices[2].x == 150.0F &&
             longStart.vertices[2].y == 445.0F,
         "long-note start uses the same expanded chip geometry");

  state.noteExpansionResult.supported = false;
  const auto unavailable =
      evaluate(renderer, runtime, model, resources, state, 2);
  expect(!unavailable.submitReady &&
             hasDiagnostic(unavailable, "skin.renderer.note.expansion"),
         "non-default note expansion fails closed without a captured phase");

  state.notes = {{.lane = 0,
                  .kind = SkinProjectedNoteKind::Invisible,
                  .submissionOrdinal = 1}};
  state.longNotes.clear();
  const auto callsBeforeInvisible = state.noteExpansionCalls;
  const auto invisibleOnly =
      evaluate(renderer, runtime, model, resources, state, 3);
  expect(invisibleOnly.submitReady &&
             invisibleOnly.submitReady->commands.size() == 1 &&
             state.noteExpansionCalls == callsBeforeInvisible,
         "invisible-only projection never requests note expansion phase");

  state.notes.clear();
  state.lines = {
      {.kind = SkinProjectedLineKind::Group, .submissionOrdinal = 1}};
  const auto callsBeforeLine = state.noteExpansionCalls;
  const auto lineOnly = evaluate(renderer, runtime, model, resources, state, 4);
  expect(lineOnly.submitReady && lineOnly.submitReady->commands.size() == 1 &&
             state.noteExpansionCalls == callsBeforeLine,
         "line-only projection never requests note expansion phase");
}

void testNoteLineCallbacksRunAfterTopLevelPreparationAndOnlyWhenDrawable() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.timerResult = 0;
  state.lines = {
      {.kind = SkinProjectedLineKind::Group, .submissionOrdinal = 1}};

  auto note = gameplayNoteObject(resources);
  note.lines.front().sprite->cycleMillis = 100;
  note.lines.front().sprite->timer = SkinTimerPropertyId{1};
  note.lines.front().destination->timer = SkinTimerPropertyId{2};
  auto laterImage = imageObject(2, 500, true);
  auto &laterSprite =
      std::get<SkinImageObject>(laterImage.payload).orderedStates.front();
  laterSprite.cycleMillis = 100;
  laterSprite.timer = SkinTimerPropertyId{3};
  resources.addImage(500, laterSprite.frames.front());

  ValidatedBeatorajaSkinModel model;
  model.model.timerProperties = {
      {.id = SkinTimerPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 51},
       .authoredOrdinal = 1},
      {.id = SkinTimerPropertyId{2},
       .source = SkinBuiltinPropertySelector{.value = 52},
       .authoredOrdinal = 2},
      {.id = SkinTimerPropertyId{3},
       .source = SkinBuiltinPropertySelector{.value = 53},
       .authoredOrdinal = 3}};
  model.model.objects = {{.id = 1,
                          .authoredName = "deferred-line",
                          .payload = std::move(note),
                          .authoredOrdinal = 1,
                          .critical = true},
                         std::move(laterImage)};
  model.model.destinations = {destination(1, 100, 0.0),
                              destination(2, 101, 0.0)};

  const auto visible = evaluate(renderer, runtime, model, resources, state);
  expect(visible.submitReady && visible.submitReady->commands.size() == 2 &&
             state.accessOrder ==
                 std::vector<int>({2'053, 2'053, 2'052, 2'052, 2'051, 2'051}),
         "nested line callbacks run during Note draw after every top-level "
         "object has prepared");

  state.accessOrder.clear();
  state.timerCalls = 0;
  auto &noteDestination = model.model.destinations.front().presentation;
  noteDestination.frames.front().clip =
      SkinSourceRect{.x = 2'000, .y = 2'000, .w = 10, .h = 10};
  const auto clipped = evaluate(renderer, runtime, model, resources, state, 2);
  expect(clipped.submitReady && clipped.submitReady->commands.size() == 1 &&
             state.accessOrder == std::vector<int>({2'053, 2'053}),
         "fully clipped Note skips nested line draw callbacks");
}

void testHiddenNoteStillPreparesEveryLaneSourceInPinnedOrder() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.booleanResult = {.value = false, .supported = true};
  state.timerResult = 0;
  auto note = gameplayNoteObject(resources);
  const std::array<SkinNoteVisualKind, 14> prepareOrder{
      SkinNoteVisualKind::Normal,          SkinNoteVisualKind::LnEnd,
      SkinNoteVisualKind::LnStart,         SkinNoteVisualKind::LnBodyActive,
      SkinNoteVisualKind::LnBodyInactive,  SkinNoteVisualKind::HcnEnd,
      SkinNoteVisualKind::HcnStart,        SkinNoteVisualKind::HcnBodyActive,
      SkinNoteVisualKind::HcnBodyInactive, SkinNoteVisualKind::HcnDamage,
      SkinNoteVisualKind::HcnReactive,     SkinNoteVisualKind::Mine,
      SkinNoteVisualKind::Hidden,          SkinNoteVisualKind::Processed};

  ValidatedBeatorajaSkinModel model;
  model.model.booleanProperties = {
      {.id = SkinBooleanPropertyId{1},
       .source = SkinBuiltinPropertySelector{.value = 40},
       .authoredOrdinal = 1}};
  int timer = 1;
  for (const auto kind : prepareOrder) {
    auto &sprite =
        std::get<SkinSpriteFrames>(note.lanes.front().visuals.at(kind));
    sprite.cycleMillis = 100;
    sprite.timer = SkinTimerPropertyId{static_cast<std::uint32_t>(timer)};
    model.model.timerProperties.push_back(
        {.id = *sprite.timer,
         .source = SkinBuiltinPropertySelector{.value = 100 + timer},
         .authoredOrdinal = static_cast<std::uint32_t>(timer)});
    ++timer;
  }
  model.model.objects = {{.id = 1,
                          .authoredName = "hidden-note-prepare",
                          .payload = std::move(note),
                          .authoredOrdinal = 1,
                          .critical = true}};
  auto presented = destination(1, 96, 0.0);
  presented.presentation.conditions = {SkinBooleanPropertyId{1}};
  model.model.destinations = {std::move(presented)};

  const auto result = evaluate(renderer, runtime, model, resources, state);
  std::vector<int> expected{1'040};
  for (int selector = 101; selector <= 114; ++selector) {
    expected.push_back(2'000 + selector);
    expected.push_back(2'000 + selector);
  }
  expect(result.submitReady && result.submitReady->commands.empty() &&
             state.accessOrder == expected,
         "runtime-hidden Note prepares normal, LN/HCN slots, mine, hidden, "
         "and processed sources before drawing nothing");
}

SkinDestination noteDistributionDestination(SkinObjectId object,
                                             double width = 100.0,
                                             double height = 100.0) {
  auto value = destination(object, object, 0.0);
  value.presentation.loop = 0;
  value.presentation.frames.front().y = 0.0;
  value.presentation.frames.front().width = width;
  value.presentation.frames.front().height = height;
  return value;
}

std::vector<const SkinGeneratedTexturedQuadCommand *>
generatedCommands(const SkinFrameEvaluationResult &result) {
  std::vector<const SkinGeneratedTexturedQuadCommand *> generated;
  if (!result.submitReady) {
    return generated;
  }
  for (const auto &command : result.submitReady->commands) {
    if (const auto *texture =
            std::get_if<SkinGeneratedTexturedQuadCommand>(&command.payload)) {
      generated.push_back(texture);
    }
  }
  return generated;
}


std::int64_t fixtureFixed(double value) {
  // Floating-point to_chars implementations can choose different shortest
  // spellings for the same value. Store micro-units as integers so fixture
  // hashes characterize the render data rather than the standard library.
  return std::llround(value * 1'000'000.0);
}

nlohmann::json fixtureVertex(const SkinVertex &vertex) {
  return {fixtureFixed(vertex.x), fixtureFixed(vertex.y), fixtureFixed(vertex.u),
          fixtureFixed(vertex.v), vertex.rgba};
}

nlohmann::json fixtureState(const SkinRenderState &state) {
  nlohmann::json scissor = nullptr;
  if (state.scissor) {
    scissor = {fixtureFixed(state.scissor->x), fixtureFixed(state.scissor->y),
               fixtureFixed(state.scissor->width),
               fixtureFixed(state.scissor->height)};
  }
  return {{"blend", static_cast<int>(state.blend)},
          {"filter", static_cast<int>(state.filter)},
          {"scissor", std::move(scissor)}};
}

nlohmann::json fixtureGeometry(const AuthoredDestinationGeometry &geometry) {
  nlohmann::json clip = nullptr;
  if (geometry.clip) {
    clip = {fixtureFixed(geometry.clip->x), fixtureFixed(geometry.clip->y),
            fixtureFixed(geometry.clip->width),
            fixtureFixed(geometry.clip->height)};
  }
  return {{"rect",
           {fixtureFixed(geometry.rect.x), fixtureFixed(geometry.rect.y),
            fixtureFixed(geometry.rect.width),
            fixtureFixed(geometry.rect.height)}},
          {"clip", std::move(clip)},
          {"center",
           {fixtureFixed(geometry.centerX), fixtureFixed(geometry.centerY)}},
          {"angle", fixtureFixed(geometry.angleDegrees)},
          {"rgba",
           {fixtureFixed(geometry.rgba[0]), fixtureFixed(geometry.rgba[1]),
            fixtureFixed(geometry.rgba[2]), fixtureFixed(geometry.rgba[3])}},
          {"blend", static_cast<int>(geometry.blend)},
          {"filter", static_cast<int>(geometry.filter)},
          {"stretch", static_cast<int>(geometry.stretch)}};
}

nlohmann::json fixtureViewport(const PlaySkinViewport &viewport) {
  const auto matrix = [](const Affine2D &value) {
    return nlohmann::json{fixtureFixed(value.m00), fixtureFixed(value.m01),
                          fixtureFixed(value.tx), fixtureFixed(value.m10),
                          fixtureFixed(value.m11), fixtureFixed(value.ty)};
  };
  return {
      {"authoredToUi", matrix(viewport.authoredToUi)},
      {"uiToAuthored", matrix(viewport.uiToAuthored)},
      {"drawableAuthoredBounds",
       {fixtureFixed(viewport.drawableAuthoredBounds.x),
        fixtureFixed(viewport.drawableAuthoredBounds.y),
        fixtureFixed(viewport.drawableAuthoredBounds.width),
        fixtureFixed(viewport.drawableAuthoredBounds.height)}},
      {"safeUiBounds",
       {fixtureFixed(viewport.safeUiBounds.x),
        fixtureFixed(viewport.safeUiBounds.y),
        fixtureFixed(viewport.safeUiBounds.width),
        fixtureFixed(viewport.safeUiBounds.height)}},
      {"valid", viewport.valid}};
}

nlohmann::json fixtureCommandBuffer(const SkinCommandBuffer &buffer) {
  nlohmann::json commands = nlohmann::json::array();
  for (const auto &command : buffer.commands) {
    nlohmann::json payload;
    if (const auto *quad =
            std::get_if<SkinTexturedQuadCommand>(&command.payload)) {
      nlohmann::json vertices = nlohmann::json::array();
      for (const auto &vertex : quad->vertices) {
        vertices.push_back(fixtureVertex(vertex));
      }
      payload = {{"type", "quad"},
                 {"resource", quad->resource},
                 {"vertices", std::move(vertices)},
                 {"state", fixtureState(quad->state)}};
    } else if (const auto *run =
                   std::get_if<SkinGlyphRunCommand>(&command.payload)) {
      nlohmann::json glyphs = nlohmann::json::array();
      for (const auto &glyph : run->glyphs) {
        nlohmann::json vertices = nlohmann::json::array();
        for (const auto &vertex : glyph.vertices) {
          vertices.push_back(fixtureVertex(vertex));
        }
        glyphs.push_back(
            {{"codepoint", static_cast<std::uint32_t>(glyph.codepoint)},
             {"vertices", std::move(vertices)}});
      }
      payload = {{"type", "glyph"},
                 {"atlas", run->atlas},
                 {"glyphs", std::move(glyphs)},
                 {"state", fixtureState(run->state)}};
    } else if (const auto *primitive =
                   std::get_if<SkinPrimitiveCommand>(&command.payload)) {
      nlohmann::json vertices = nlohmann::json::array();
      for (const auto &vertex : primitive->vertices) {
        vertices.push_back(fixtureVertex(vertex));
      }
      payload = {{"type", "primitive"},
                 {"kind", static_cast<int>(primitive->kind)},
                 {"vertices", std::move(vertices)},
                 {"state", fixtureState(primitive->state)}};
    } else {
      const auto &bga = std::get<SkinBgaCommand>(command.payload);
      payload = {{"type", "bga"},
                 {"geometry", fixtureGeometry(bga.authoredGeometry)},
                 {"viewport", fixtureViewport(bga.viewport)},
                 {"ordinal", bga.authoredOrdinal}};
    }
    commands.push_back({{"ordinal", command.authoredOrdinal},
                        {"sourceObject", command.sourceObject},
                        {"payload", std::move(payload)}});
  }
  nlohmann::json batches = nlohmann::json::array();
  for (const auto &batch : buffer.adjacentBatches) {
    batches.push_back({batch.firstCommand, batch.commandCount});
  }
  return {{"frameSerial", buffer.frameSerial},
          {"commands", std::move(commands)},
          {"batches", std::move(batches)}};
}

SkinFrameEvaluationResult
evaluateAllV1Fixture(const PlaySkinViewport &viewport) {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.integerResult = {.value = 42, .supported = true};
  state.floatResult = {.value = 0.5, .supported = true};
  state.gaugeResult = {.supported = true,
                       .value = 50.0,
                       .gaugeType = 0,
                       .minimum = 0.0,
                       .maximum = 100.0,
                       .border = 20.0};
  state.judgeResult = {.supported = true,
                       .optionalZeroBasedGrade = 0,
                       .combo = 0,
                       .maximumGauge = false};
  state.notes = {{.lane = 0,
                  .kind = SkinProjectedNoteKind::Normal,
                  .submissionOrdinal = 1},
                 {.lane = 0,
                  .kind = SkinProjectedNoteKind::Invisible,
                  .authoredYDisplacement = 15.0,
                  .submissionOrdinal = 2},
                 {.lane = 0,
                  .kind = SkinProjectedNoteKind::Mine,
                  .authoredYDisplacement = 30.0,
                  .submissionOrdinal = 3},
                 {.lane = 0,
                  .kind = SkinProjectedNoteKind::Normal,
                  .authoredYDisplacement = 45.0,
                  .judged = true,
                  .submissionOrdinal = 4}};
  state.longNotes = {{.lane = 0,
                      .mode = SkinProjectedLongNoteMode::LN,
                      .headAuthoredYDisplacement = 60.0,
                      .tailAuthoredYDisplacement = 100.0,
                      .submissionOrdinal = 5},
                     {.lane = 0,
                      .mode = SkinProjectedLongNoteMode::LN,
                      .headAuthoredYDisplacement = 105.0,
                      .tailAuthoredYDisplacement = 145.0,
                      .active = true,
                      .submissionOrdinal = 6},
                     {.lane = 0,
                      .mode = SkinProjectedLongNoteMode::CN,
                      .headAuthoredYDisplacement = 150.0,
                      .tailAuthoredYDisplacement = 190.0,
                      .submissionOrdinal = 7},
                     {.lane = 0,
                      .mode = SkinProjectedLongNoteMode::HCN,
                      .headAuthoredYDisplacement = 195.0,
                      .tailAuthoredYDisplacement = 235.0,
                      .submissionOrdinal = 8},
                     {.lane = 0,
                      .mode = SkinProjectedLongNoteMode::HCN,
                      .headAuthoredYDisplacement = 240.0,
                      .tailAuthoredYDisplacement = 280.0,
                      .active = true,
                      .submissionOrdinal = 9},
                     {.lane = 0,
                      .mode = SkinProjectedLongNoteMode::HCN,
                      .headAuthoredYDisplacement = 285.0,
                      .tailAuthoredYDisplacement = 325.0,
                      .damaged = true,
                      .submissionOrdinal = 10},
                     {.lane = 0,
                      .mode = SkinProjectedLongNoteMode::HCN,
                      .headAuthoredYDisplacement = 330.0,
                      .tailAuthoredYDisplacement = 370.0,
                      .reactive = true,
                      .submissionOrdinal = 11}};
  state.lines = {
      {.kind = SkinProjectedLineKind::Group, .submissionOrdinal = 12},
      {.kind = SkinProjectedLineKind::Bpm,
       .authoredYDisplacement = 10.0,
       .submissionOrdinal = 13},
      {.kind = SkinProjectedLineKind::Stop,
       .authoredYDisplacement = 20.0,
       .submissionOrdinal = 14},
      {.kind = SkinProjectedLineKind::Time,
       .authoredYDisplacement = 30.0,
       .submissionOrdinal = 15}};

  resources.addImage(10, {.x = 0, .y = 0, .w = 10, .h = 10});
  const auto numberRegions = glyphRegions(10);
  const auto floatRegions = glyphRegions(13);
  resources.addImageAtlas(20, numberRegions, 100, 20);
  resources.addImageAtlas(21, floatRegions, 130, 20);
  resources.addTextAtlas(4, avAtlas());
  resources.addImage(30, {.x = 0, .y = 0, .w = 10, .h = 10});
  resources.addImage(31, {.x = 10, .y = 20, .w = 10, .h = 10}, 100, 100);
  resources.addImage(40, {.x = 0, .y = 0, .w = 10, .h = 10});

  SkinNumberObject number;
  number.digits.positive = glyphSprite(20, numberRegions);
  number.digits.glyphsPerAnimationFrame = 10;
  number.value = SkinIntegerPropertyId{1};
  number.digitCount = 2;
  SkinFloatObject floating;
  floating.digits.positive = glyphSprite(21, floatRegions);
  floating.digits.glyphsPerAnimationFrame = 13;
  floating.value = SkinFloatPropertyId{1};
  floating.integerDigits = 1;
  floating.fractionalDigits = 1;
  SkinSliderObject slider;
  slider.knob = singleFrameSprite(30);
  slider.value = SkinFloatPropertyId{1};
  slider.direction = 1;
  slider.range = 20.0;
  SkinGraphObject graph;
  graph.fill = {.resource = 31,
                .frames = {{.x = 10, .y = 20, .w = 10, .h = 10}}};
  graph.value = SkinFloatPropertyId{1};
  graph.direction = 0;
  SkinGaugeObject gauge;
  gauge.parts = 2;
  gauge.animation = SkinGaugeAnimationType::Increase;
  gauge.animationRange = 0;
  gauge.animationCycleMillis = 4;
  for (int role = 0; role < 36; ++role) {
    const SkinResourceId resource = 1'000 + role;
    resources.addImage(resource, {.x = 0, .y = 0, .w = 10, .h = 10});
    gauge.orderedNodes.push_back(singleFrameSprite(resource));
  }
  SkinJudgeObject judge;
  judge.grades.resize(7);
  judge.grades[0].image = SkinNestedObjectPresentation{
      .object = 9, .destination = destination(9, 80, 470.0).presentation};
  auto spriteNote = gameplayNoteObject(resources);
  auto synthesizedNote = gameplayNoteObject(resources);
  for (auto &[kind, visual] : synthesizedNote.lanes.front().visuals) {
    visual = SkinSynthesizedNoteVisual{.kind = kind};
  }
  auto hiddenSprite = singleFrameSprite(3'000);
  auto liftSprite = singleFrameSprite(3'001);
  resources.addImage(3'000, hiddenSprite.frames.front());
  resources.addImage(3'001, liftSprite.frames.front());

  ValidatedBeatorajaSkinModel model;
  model.model.integerProperties = {
      {.id = SkinIntegerPropertyId{1},
       .domain = SkinIntegerPropertyDomain::IntegerValue,
       .source = SkinBuiltinPropertySelector{.value = 61},
       .authoredOrdinal = 1}};
  model.model.floatProperties = {
      {.id = SkinFloatPropertyId{1},
       .domain = SkinFloatPropertyDomain::Rate,
       .source = SkinBuiltinPropertySelector{.value = 62},
       .authoredOrdinal = 2}};
  model.model.objects = {
      imageObject(1, 10, true),
      {.id = 2,
       .authoredName = "fixture-number",
       .payload = std::move(number),
       .authoredOrdinal = 2,
       .critical = true},
      {.id = 3,
       .authoredName = "fixture-float",
       .payload = std::move(floating),
       .authoredOrdinal = 3,
       .critical = true},
      textObject(4, true),
      {.id = 5,
       .authoredName = "fixture-slider",
       .payload = std::move(slider),
       .authoredOrdinal = 5,
       .critical = true},
      {.id = 6,
       .authoredName = "fixture-graph",
       .payload = std::move(graph),
       .authoredOrdinal = 6,
       .critical = true},
      {.id = 7,
       .authoredName = "fixture-gauge",
       .payload = std::move(gauge),
       .authoredOrdinal = 7,
       .critical = true},
      {.id = 8,
       .authoredName = "fixture-judge",
       .payload = std::move(judge),
       .authoredOrdinal = 8,
       .critical = true},
      imageObject(9, 40, false),
      {.id = 10,
       .authoredName = "fixture-note",
       .payload = std::move(spriteNote),
       .authoredOrdinal = 10,
       .critical = true},
      {.id = 11,
       .authoredName = "fixture-synthesized-note",
       .payload = std::move(synthesizedNote),
       .authoredOrdinal = 11,
       .critical = true},
      {.id = 12,
       .authoredName = "fixture-hidden",
       .payload = SkinCoverObject{.kind = SkinCoverKind::Hidden,
                                  .sprite = std::move(hiddenSprite),
                                  .disappearLine = 150.0,
                                  .disappearLineLinksLift = false},
       .authoredOrdinal = 12,
       .critical = true},
      {.id = 13,
       .authoredName = "fixture-lift",
       .payload = SkinCoverObject{.kind = SkinCoverKind::Lift,
                                  .sprite = std::move(liftSprite),
                                  .disappearLine = 150.0,
                                  .disappearLineLinksLift = false},
       .authoredOrdinal = 13,
       .critical = true},
      {.id = 14,
       .authoredName = "fixture-bga",
       .payload = SkinBgaObject{},
       .authoredOrdinal = 14,
       .critical = true}};

  auto sizedDestination = [](SkinObjectId object, std::uint32_t ordinal,
                             double x, double y, double width, double height) {
    auto value = destination(object, ordinal, x);
    value.presentation.frames.front().y = y;
    value.presentation.frames.front().width = width;
    value.presentation.frames.front().height = height;
    return value;
  };
  model.model.destinations = {
      sizedDestination(1, 10, 10.0, 10.0, 30.0, 20.0),
      sizedDestination(2, 20, 50.0, 10.0, 10.0, 20.0),
      sizedDestination(3, 30, 90.0, 10.0, 10.0, 20.0),
      sizedDestination(4, 40, 140.0, 10.0, 100.0, 20.0),
      sizedDestination(5, 50, 250.0, 10.0, 20.0, 20.0),
      sizedDestination(6, 60, 300.0, 10.0, 40.0, 20.0),
      sizedDestination(7, 70, 350.0, 10.0, 100.0, 20.0),
      sizedDestination(8, 80, 0.0, 0.0, 10.0, 10.0),
      sizedDestination(10, 90, 0.0, 0.0, 10.0, 10.0),
      sizedDestination(11, 100, 0.0, 0.0, 10.0, 10.0),
      sizedDestination(12, 110, 600.0, 100.0, 100.0, 100.0),
      sizedDestination(13, 120, 720.0, 100.0, 100.0, 100.0),
      sizedDestination(14, 130, 500.0, 300.0, 640.0, 360.0)};
  model.model.destinations.back().presentation.stretch =
      SkinStretchMode::KeepAspectRatioFitInner;

  static const BeatorajaSkinConfiguration configuration;
  return renderer.evaluateFrame({.frameSerial = 1,
                                 .sessionSerial = 1,
                                 .visualTimeMicros = 0,
                                 .model = model,
                                 .configuration = configuration,
                                 .resources = resources,
                                 .viewport = viewport,
                                 .runtime = &runtime.runtime(),
                                 .state = state});
}

const SkinGeneratedTexturedQuadCommand *generatedTexture(
    const SkinDrawCommand &command) {
  return std::get_if<SkinGeneratedTexturedQuadCommand>(&command.payload);
}

std::uint32_t generatedRgba(const SkinGeneratedTexturedQuadCommand &command,
                            int x, int y) {
  if (command.texture.rgba == nullptr || x < 0 || y < 0 ||
      x >= command.texture.width || y >= command.texture.height) return 0;
  const std::size_t offset =
      (static_cast<std::size_t>(y) * command.texture.width + x) * 4U;
  const auto &pixels = *command.texture.rgba;
  return (static_cast<std::uint32_t>(pixels[offset]) << 24U) |
         (static_cast<std::uint32_t>(pixels[offset + 1U]) << 16U) |
         (static_cast<std::uint32_t>(pixels[offset + 2U]) << 8U) |
         pixels[offset + 3U];
}

float generatedMinimumX(const SkinGeneratedTexturedQuadCommand &command) {
  return std::ranges::min(command.vertices, {}, &SkinVertex::x).x;
}

float generatedMaximumX(const SkinGeneratedTexturedQuadCommand &command) {
  return std::ranges::max(command.vertices, {}, &SkinVertex::x).x;
}

std::array<SkinJudgeWindow, 5> generatedJudgeWindows();

void testSoftwarePixmapMatchesPinnedGdx2dCompositing() {
  expect(!SkinSoftwarePixmap::create(
              SkinResourcePolicy::maximumDimension + 1, 1),
         "software Pixmap rejects oversized dimensions before allocation");
  auto pixmap = SkinSoftwarePixmap::create(5, 5);
  expect(pixmap.has_value(), "bounded software Pixmap allocates");
  if (!pixmap) return;
  pixmap->fillRectangle(0, 0, 3, 3, 0xff000080U);
  pixmap->fillRectangle(1, 1, 3, 3, 0x00ff0080U);
  pixmap->drawLine(0, 4, 4, 0, 0x0000ff80U);
  pixmap->fillTriangle(2, 0, 4, 4, 0, 4, 0xffffff80U);
  const SkinGeneratedTexturedQuadCommand command{
      .texture = {.width = 5, .height = 5, .rgba = pixmap->pixels()}};
  expect(generatedRgba(command, 0, 0) == 0x80000080U &&
             generatedRgba(command, 1, 1) == 0x408000bfU &&
             pixmap->maximumAlpha() >= 0xbfU,
         "software Pixmap uses gdx2d RGBA8888 SourceOver for overlapping "
         "primitives rather than independently blending them at destination");
  auto linePixmap = SkinSoftwarePixmap::create(5, 5);
  auto trianglePixmap = SkinSoftwarePixmap::create(5, 5);
  if (!linePixmap || !trianglePixmap) return;
  linePixmap->drawLine(0, 4, 4, 0, 0x0000ff80U);
  trianglePixmap->fillTriangle(2, 0, 4, 4, 0, 4, 0xffffff80U);
  const SkinGeneratedTexturedQuadCommand lineCommand{
      .texture = {.width = 5, .height = 5, .rgba = linePixmap->pixels()}};
  const SkinGeneratedTexturedQuadCommand triangleCommand{
      .texture = {.width = 5,
                  .height = 5,
                  .rgba = trianglePixmap->pixels()}};
  expect(generatedRgba(lineCommand, 2, 2) == 0x00008080U &&
             generatedRgba(lineCommand, 2, 1) == 0U &&
             generatedRgba(triangleCommand, 2, 2) == 0x80808080U,
         "software Pixmap matches pinned Bresenham line and scanline triangle "
         "coverage before texture upload");
  trianglePixmap->clear(0U);
  trianglePixmap->fillTriangle(std::numeric_limits<int>::min(), 0,
                               std::numeric_limits<int>::max(), 4, 0, 2,
                               0xffffffffU);
  expect(trianglePixmap->maximumAlpha() == 0xffU,
         "software Pixmap bounds extreme triangle arithmetic without signed "
         "overflow before clipping it to the canvas");
}

std::vector<SkinBpmGraphPoint> generatedBpmGimmickSeries() {
  return {
      {.chartTimeMicros = 0,
       .bpm = 120.0,
       .scroll = 1.0,
       .bpmTimesScroll = 120.0,
       .graphSpeed = 120.0,
       .emitsGraphPoint = true,
       .synthetic = true},
      {.chartTimeMicros = 1'000'000,
       .bpm = 15.0,
       .scroll = 0.5,
       .bpmTimesScroll = 7.5,
       .graphSpeed = 7.5,
       .emitsGraphPoint = true},
      {.chartTimeMicros = 2'000'000,
       .bpm = 240.0,
       .scroll = 8.0,
       .bpmTimesScroll = 1920.0,
       .graphSpeed = 1920.0,
       .emitsGraphPoint = true},
      {.chartTimeMicros = 3'000'000,
       .bpm = 120.0,
       .scroll = 2.0,
       .bpmTimesScroll = 240.0,
       .graphSpeed = 240.0,
       .emitsGraphPoint = true},
      {.chartTimeMicros = 4'000'000,
       .bpm = 120.0,
       .scroll = 1.0,
       .bpmTimesScroll = 120.0,
       .stopMicros = 500'000,
       .graphSpeed = 0.0,
       .emitsGraphPoint = true},
      {.chartTimeMicros = 5'000'000,
       .bpm = 120.0,
       .scroll = 1.0,
       .bpmTimesScroll = 120.0,
       .graphSpeed = 120.0,
       .emitsGraphPoint = true,
       .synthetic = true},
  };
}

void testGeneratedBpmPixmapPreservesSourceRasterRevealAndIntegration() {
  SkinBpmGraphObject graph;
  graph.delayMillis = 1'000;
  const auto series = generatedBpmGimmickSeries();
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 80.0, .height = 80.0};
  geometry.rgba = {0.5F, 1.0F, 1.0F, 0.5F};
  geometry.blend = SkinBlendMode::Additive;
  geometry.filter = SkinFilterMode::Linear;
  const auto rendered = renderSkinBpmGraph(
      {.sourceObject = 7,
       .authoredOrdinal = 9,
       .graph = graph,
       .state = {.bpmSeries = series,
                 .mainBpm = 120.0,
                 .minimumBpm = 7.5,
                 .maximumBpm = 1920.0},
       .geometry = geometry,
       .viewport = viewport(),
       .elapsedMillis = 500,
       .maximumCommands = 1,
       .maximumPrimitiveVertices = 0});
  const auto *texture = rendered.commands.size() == 1
                            ? generatedTexture(rendered.commands.front())
                            : nullptr;
  expect(!rendered.failure && texture != nullptr &&
             texture->texture.width == 80 && texture->texture.height == 80 &&
             generatedRgba(*texture, 13, 2) == graph.transitionRgba &&
             generatedRgba(*texture, 0, 39) == graph.mainRgba &&
             generatedRgba(*texture, 14, 0) == graph.minimumRgba &&
             generatedRgba(*texture, 27, 78) == graph.maximumRgba &&
             generatedRgba(*texture, 53, 0) == graph.stopRgba &&
             generatedMinimumX(*texture) == 0.0F &&
             generatedMaximumX(*texture) == 40.0F &&
             texture->state.blend == SkinBlendMode::Additive &&
             texture->state.filter == SkinFilterMode::Linear &&
             texture->vertices.front().rgba == 0x7fffff7fU,
         "BPM Pixmap precomposes pinned log bands and transition overlap, "
         "then reveals and destination-modulates one texture command");

  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  state.graphResult = {.bpmSeries = series,
                       .mainBpm = 120.0,
                       .minimumBpm = 7.5,
                       .maximumBpm = 1920.0};
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1,
                          .authoredName = "bpm",
                          .payload = SkinBpmGraphObject{},
                          .authoredOrdinal = 1}};
  model.model.destinations = {noteDistributionDestination(1, 80.0, 80.0)};
  const auto integrated = evaluate(renderer, runtime, model, resources, state);
  const auto steady = evaluate(renderer, runtime, model, resources, state, 2,
                               16'000);
  const auto cacheStats = renderer.generatedTextureCacheStatsForTesting();
  expect(integrated.submitReady && integrated.diagnostics.empty() &&
             steady.submitReady && steady.diagnostics.empty() &&
             generatedCommands(integrated).size() == 1 &&
             generatedCommands(steady).size() == 1 &&
             cacheStats.pixmapAllocations == 2 &&
             cacheStats.rasterizations == 1 && cacheStats.reuses == 1,
         "Skin2DRenderer publishes and reuses one session-owned BPM Pixmap "
         "without a steady-frame CPU allocation");
}

void testAuthoredNoteDistributionUsesActivePracticeRangeAndSpeed() {
  RuntimeHarness runtime;
  Skin2DRenderer renderer;
  FakeResources resources;
  FakeState state;
  std::array<SkinNormalDistribution, 10> buckets{};
  buckets[0][0] = 1;
  state.graphResult.normalDistribution = buckets;
  state.timerResults[41] = 0;
  state.practiceResult.supported = true;
  state.practiceResult.active = true;
  state.practiceResult.startTimeMillis = 1'000;
  state.practiceResult.endTimeMillis = 5'000;
  state.practiceResult.frequencyPercent = 150;
  ValidatedBeatorajaSkinModel model;
  model.model.objects = {{.id = 1, .authoredName = "distribution",
                          .payload = SkinNoteDistributionGraphObject{},
                          .authoredOrdinal = 1}};
  model.model.destinations = {noteDistributionDestination(1)};
  const auto active = evaluate(renderer, runtime, model, resources, state, 1, 2'000'000);
  const auto textures = generatedCommands(active);
  expect(active.submitReady && textures.size() == 3 &&
             generatedRgba(*textures[2], 5, 0) == 0x80ff80ffU &&
             generatedRgba(*textures[2], 25, 0) == 0xff8080ffU &&
             generatedRgba(*textures[2], 15, 0) == 0xffffffffU &&
             generatedRgba(*textures[2], 10, 0) == 0U,
         "authored graph draws practice start/end and a 150 percent play cursor");
  state.practiceResult.active = false;
  const auto playing = evaluate(renderer, runtime, model, resources, state, 2, 2'100'000);
  const auto normal = generatedCommands(playing);
  expect(playing.submitReady && normal.size() == 3 &&
             generatedRgba(*normal[2], 5, 0) == 0U &&
             generatedRgba(*normal[2], 25, 0) == 0U &&
             generatedRgba(*normal[2], 10, 0) == 0xffffffffU,
         "outside the practice menu authored graphs keep the ordinary play cursor");
}

SkinGameplayGraphStateView generatedGaugeState(std::span<const float> history,
                                                int type = 0) {
  return {.gaugeHistory = history,
          .gaugeType = type,
          .gaugeMinimum = 2.0F,
          .gaugeMaximum = 100.0F,
          .gaugeBorder = 80.0F,
          .gaugeSupported = true};
}

void testGeneratedGaugePixmapPreservesLayersCrossingAndBudget() {
  SkinGaugeGraphObject graph;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 100.0, .height = 100.0};
  const std::array<float, 2> rising{20.0F, 90.0F};
  const auto rendered = renderSkinGaugeGraph(
      {.sourceObject = 8,
       .authoredOrdinal = 10,
       .graph = graph,
       .state = generatedGaugeState(rising),
       .geometry = geometry,
       .viewport = viewport(),
       .elapsedMillis = 750,
       .maximumCommands = 2,
       .maximumPrimitiveVertices = 0});
  const auto *background = rendered.commands.size() == 2
                               ? generatedTexture(rendered.commands[0])
                               : nullptr;
  const auto *shape = rendered.commands.size() == 2
                          ? generatedTexture(rendered.commands[1])
                          : nullptr;
  expect(!rendered.failure && background != nullptr && shape != nullptr &&
             generatedRgba(*background, 10, 10) == graph.rgba[0][3] &&
             generatedRgba(*background, 10, 90) == graph.rgba[0][1] &&
             generatedRgba(*shape, 0, 20) == graph.rgba[0][2] &&
             generatedRgba(*shape, 0, 80) == graph.rgba[0][0] &&
             generatedRgba(*shape, 20, 88) == graph.rgba[0][0] &&
             generatedMaximumX(*shape) == 50.0F &&
             shape->vertices[1].u == 0.5F,
         "gauge background and crossing shape retain separate source Pixmaps "
         "and the 1500ms reveal crops rather than stretches the shape");
  const auto bounded = renderSkinGaugeGraph(
      {.sourceObject = 8,
       .authoredOrdinal = 10,
       .graph = graph,
       .state = generatedGaugeState(rising),
       .geometry = geometry,
       .viewport = viewport(),
       .elapsedMillis = 1'500,
       .maximumCommands = 1,
       .maximumPrimitiveVertices = 0});
  expect(bounded.failure && bounded.commands.empty(),
         "gauge generated-layer command overflow remains atomic");
}

void testGeneratedCourseGaugePixmapMarksStageBoundaries() {
  SkinGaugeGraphObject graph;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 100.0, .height = 100.0};
  const std::array<float, 4> history{10.0F, 20.0F, 30.0F, 40.0F};
  const std::array<std::size_t, 2> sections{2, 4};
  const auto rendered = renderSkinGaugeGraph(
      {.sourceObject = 9,
       .authoredOrdinal = 11,
       .graph = graph,
       .state = {.gaugeHistory = history,
                 .gaugeHistorySections = sections,
                 .gaugeType = 0,
                 .gaugeMaximum = 100.0F,
                 .gaugeBorder = 80.0F,
                 .gaugeSupported = true},
       .geometry = geometry,
       .viewport = viewport(),
       .elapsedMillis = 1'500,
       .maximumCommands = 2,
       .maximumPrimitiveVertices = 0});
  const auto *shape = rendered.commands.size() == 2
                          ? generatedTexture(rendered.commands[1])
                          : nullptr;
  expect(!rendered.failure && shape != nullptr &&
             generatedRgba(*shape, 25, 70) == 0xffffffffU &&
             generatedRgba(*shape, 75, 70) != 0xffffffffU,
         "course gauge graphs mark source stage boundaries but not the final "
         "history endpoint");
}

void testGeneratedNotePixmapPreservesPmsOrderGapsCursorAndFloatReveal() {
  std::array<SkinJudgeDistribution, 2> distribution{};
  distribution[0][0] = 1;
  distribution[0][1] = 1;
  SkinGameplayGraphStateView state;
  state.judgementDistribution = distribution;
  SkinNoteDistributionGraphObject graph;
  graph.type = SkinNoteDistributionGraphType::Judge;
  graph.backgroundTextureOff = true;
  graph.delayMillis = 1'000;
  graph.reverseOrder = true;
  graph.noGap = true;
  graph.noHorizontalGap = true;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 100.5, .height = 100.0};
  const auto rendered = renderSkinNoteDistributionGraph(
      {.sourceObject = 9,
       .authoredOrdinal = 11,
       .graph = graph,
       .state = state,
       .geometry = geometry,
       .viewport = viewport(),
       .pmsMode = true,
       .elapsedMillis = 500,
       .startMillis = 0,
       .maximumCommands = 3,
       .maximumPrimitiveVertices = 0});
  const auto *shape = rendered.commands.size() == 2
                          ? generatedTexture(rendered.commands[0])
                          : nullptr;
  const auto *cursor = rendered.commands.size() == 2
                           ? generatedTexture(rendered.commands[1])
                           : nullptr;
  expect(!rendered.failure && rendered.commands.size() == 2 &&
             shape != nullptr && cursor != nullptr &&
             generatedRgba(*shape, 0, 0) == 0xff5eb0ffU &&
             generatedRgba(*shape, 4, 4) == 0xff5eb0ffU &&
             generatedRgba(*shape, 0, 5) == 0x555555ffU &&
             generatedRgba(*cursor, 0, 0) == 0x80ff80ffU &&
             generatedMaximumX(*shape) == 50.25F &&
             shape->vertices[1].u == 0.5F,
         "note distribution precomposes PMS reverse order and no-gap cells, "
         "keeps cursor separate, and preserves its float destination reveal");
}

void testGeneratedHitErrorPixmapPreservesEmaAndDestinationState() {
  SkinHitErrorVisualizerObject visualizer;
  visualizer.width = 101;
  visualizer.judgeWidthMillis = 50;
  visualizer.lineWidth = 1;
  visualizer.windowLength = 3;
  visualizer.hitErrorMode = false;
  visualizer.emaMode = 3;
  visualizer.centerRgba = 0x20406080U;
  visualizer.emaRgba = 0xff0000ffU;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 10.0, .y = 20.0, .width = 202.0, .height = 12.0};
  geometry.clip = AuthoredRect{.x = 0.0,
                               .y = 0.0,
                               .width = 200.0,
                               .height = 100.0};
  geometry.rgba = {0.5F, 0.5F, 0.5F, 0.5F};
  geometry.blend = SkinBlendMode::Additive;
  geometry.filter = SkinFilterMode::Linear;
  const auto rendered = renderSkinHitErrorVisualizer(
      {.sourceObject = 10,
       .authoredOrdinal = 12,
       .visualizer = visualizer,
       .state = {},
       .emaMillis = 10,
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 1,
       .maximumPrimitiveVertices = 0});
  const auto *texture = rendered.commands.size() == 1
                            ? generatedTexture(rendered.commands.front())
                            : nullptr;
  expect(!rendered.failure && texture != nullptr &&
             generatedRgba(*texture, 40, 5) == visualizer.emaRgba &&
             generatedRgba(*texture, 50, 5) == 0x10203080U &&
             texture->state.blend == SkinBlendMode::Additive &&
             texture->state.filter == SkinFilterMode::Linear &&
             texture->state.scissor.has_value() &&
             texture->vertices.front().rgba == 0x7f7f7f7fU,
         "hit-error line, triangle, and centre overlap in one Pixmap before "
         "destination tint, filtering, blend, and clip");

  SkinHitErrorVisualizerPresentationState presentation;
  auto recent = emptySkinRecentJudgeTimings();
  recent[1] = 20;
  const auto windows = generatedJudgeWindows();
  SkinGameplayGraphStateView state{.judgeWindows = windows,
                                   .recentJudgeTimingsMillis = recent,
                                   .recentJudgeTimingIndex = 1};
  visualizer.alpha = 0.5F;
  expect(advanceSkinHitErrorVisualizerEma(visualizer, state, presentation) &&
             presentation.emaMillis == 10 &&
             !advanceSkinHitErrorVisualizerEma(visualizer, state,
                                               presentation),
         "hit-error EMA advances exactly once for each recent-index change");
}

void testGeneratedTimingPixmapPreservesBandsLinesAndZeroAlphaBudget() {
  SkinTimingVisualizerObject visualizer;
  visualizer.centerRgba = 0xffffffffU;
  visualizer.drawDecay = false;
  const auto windows = generatedJudgeWindows();
  auto recent = emptySkinRecentJudgeTimings();
  recent[1] = 0;
  recent[2] = 10;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 301.0, .height = 100.0};
  const auto rendered = renderSkinTimingVisualizer(
      {.sourceObject = 11,
       .authoredOrdinal = 13,
       .visualizer = visualizer,
       .state = {.judgeWindows = windows,
                 .recentJudgeTimingsMillis = recent,
                 .recentJudgeTimingIndex = 0},
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 3,
       .maximumPrimitiveVertices = 8});
  const auto *background = !rendered.commands.empty()
                               ? generatedTexture(rendered.commands.front())
                               : nullptr;
  expect(!rendered.failure && background != nullptr &&
             rendered.commands.size() == 3 &&
             rendered.primitiveVertices == 8 &&
             generatedRgba(*background, 147, 0) ==
                 visualizer.judgeRgba[0] &&
             generatedRgba(*background, 142, 0) ==
                 visualizer.judgeRgba[1] &&
             generatedRgba(*background, 132, 0) ==
                 visualizer.judgeRgba[2] &&
             generatedRgba(*background, 122, 0) ==
                 visualizer.judgeRgba[3] &&
             generatedRgba(*background, 102, 0) ==
                 visualizer.judgeRgba[4] &&
             std::holds_alternative<SkinPrimitiveCommand>(
                 rendered.commands[1].payload) &&
             std::holds_alternative<SkinPrimitiveCommand>(
                 rendered.commands[2].payload),
         "timing background bands precompose once while recent white-source "
         "line draws retain their independent destination blending");

  geometry.rgba = {0.0F, 0.0F, 0.0F, 0.001F};
  const auto explicitLines = renderSkinTimingVisualizer(
      {.sourceObject = 11,
       .authoredOrdinal = 13,
       .visualizer = visualizer,
       .state = {.judgeWindows = windows,
                 .recentJudgeTimingsMillis = recent,
                 .recentJudgeTimingIndex = 0},
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 0,
       .maximumPrimitiveVertices = 0});
  expect(explicitLines.failure.has_value(),
         "timing recent lines retain their explicit source color and consume "
         "their own budget even when destination tint hides the background");
}

void testTimingRecentLinesUseExplicitColorZeroAngleAndPerLineStretch() {
  SkinTimingVisualizerObject visualizer;
  visualizer.lineRgba = 0x336699ffU;
  visualizer.centerRgba = 0U;
  visualizer.judgeRgba.fill(0U);
  visualizer.drawDecay = false;
  auto recent = emptySkinRecentJudgeTimings();
  recent[0] = 0;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 10.0, .y = 20.0, .width = 100.0, .height = 50.0};
  geometry.clip = AuthoredRect{.x = 0.0, .y = 0.0,
                               .width = 200.0, .height = 200.0};
  geometry.angleDegrees = 90.0;
  geometry.rgba = {0.0F, 1.0F, 0.0F, 0.25F};
  geometry.blend = SkinBlendMode::Additive;
  geometry.filter = SkinFilterMode::Linear;
  geometry.stretch = SkinStretchMode::KeepAspectRatioFitInner;
  const auto rendered = renderSkinTimingVisualizer(
      {.sourceObject = 91,
       .authoredOrdinal = 92,
       .visualizer = visualizer,
       .state = {.judgeWindows = generatedJudgeWindows(),
                 .recentJudgeTimingsMillis = recent,
                 .recentJudgeTimingIndex = 0},
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 2,
       .maximumPrimitiveVertices = 4});
  const auto *line = rendered.commands.size() == 2
                         ? std::get_if<SkinPrimitiveCommand>(
                               &rendered.commands[1].payload)
                         : nullptr;
  if (line == nullptr || line->vertices.size() != 4) {
    expect(false, "timing recent line lowers to one stretched solid quad");
    return;
  }
  const auto [minimumX, maximumX] = std::ranges::minmax(
      line->vertices, {}, &SkinVertex::x);
  const auto [minimumY, maximumY] = std::ranges::minmax(
      line->vertices, {}, &SkinVertex::y);
  expect(!rendered.failure && line->state.blend == SkinBlendMode::Additive &&
             line->state.filter == SkinFilterMode::Linear &&
             line->state.scissor.has_value() &&
             std::ranges::all_of(line->vertices, [](const SkinVertex &vertex) {
               return vertex.rgba == 0xff996633U;
             }) &&
             std::abs((maximumX.x - minimumX.x) - 1.0F) < 0.001F &&
             std::abs((maximumY.y - minimumY.y) - 1.0F) < 0.001F,
         "timing line ignores destination tint/angle, preserves state, and "
         "applies fit-inner to its own 1x1 source");
}

void testGeneratedPixmapCacheBoundsCpuBeforeAllocationAndHonorsCadence() {
  SkinGeneratedTextureCache cache(
      {.maximumTextures = 2, .maximumBytes = 64});
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 2.0, .height = 2.0};
  const auto render = [&](SkinObjectId object, std::uint64_t revision,
                          std::int64_t nowMillis, int cadenceMillis) {
    SkinGeneratedTextureRaster raster(
        {.sourceObject = object,
         .authoredOrdinal = static_cast<std::uint32_t>(object),
         .geometry = geometry,
         .viewport = viewport(),
         .elapsedMillis = nowMillis,
         .maximumCommands = 1,
         .maximumPrimitiveVertices = 0,
         .diagnosticObject = "cache cadence fixture",
         .cache = &cache,
         .contentRevision = revision,
         .minimumUpdateIntervalMillis = cadenceMillis});
    if (raster.drawable()) {
      raster.appendRectangle(0, 0, 2, 2,
                             revision == 1 ? 0xff0000ffU : 0x00ff00ffU);
    }
    return raster.take();
  };

  const auto first = render(1, 1, 0, 50);
  const auto reused = render(1, 1, 10, 50);
  const auto deferred = render(1, 2, 49, 50);
  const auto refreshed = render(1, 2, 50, 50);
  const auto second = render(2, 1, 0, 0);
  const auto rejected = render(3, 1, 0, 0);
  const auto firstTexture = first.commands.empty()
                                ? nullptr
                                : generatedTexture(first.commands.front());
  const auto deferredTexture = deferred.commands.empty()
                                   ? nullptr
                                   : generatedTexture(deferred.commands.front());
  const auto refreshedTexture = refreshed.commands.empty()
                                    ? nullptr
                                    : generatedTexture(refreshed.commands.front());
  const auto stats = cache.stats();
  expect(firstTexture && deferredTexture && refreshedTexture &&
             !reused.failure && !second.failure && rejected.failure &&
             generatedRgba(*firstTexture, 0, 0) == 0xff0000ffU &&
             generatedRgba(*deferredTexture, 0, 0) == 0xff0000ffU &&
             generatedRgba(*refreshedTexture, 0, 0) == 0x00ff00ffU &&
             stats.pixmapAllocations == 4 && stats.rasterizations == 3 &&
             stats.alphaScans == 3 && stats.reuses == 2 &&
             stats.allocatedBytes == 64,
         "session Pixmap cache preflights aggregate double-buffer bytes, "
         "reuses steady pixels and alpha, and refreshes only at the declared "
         "cadence");
}

void testGeneratedGaugeCacheRefreshesEveryPublishedHistoryRevision() {
  SkinGeneratedTextureCache cache;
  SkinGaugeGraphObject graph;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 20.0, .height = 10.0};
  const std::array<float, 3> firstHistory{20.0F, 40.0F, 60.0F};
  const std::array<float, 3> secondHistory{80.0F, 50.0F, 30.0F};
  const auto render = [&](std::span<const float> history,
                          std::uint64_t revision) {
    return renderSkinGaugeGraph(
        {.sourceObject = 41,
         .authoredOrdinal = 42,
         .graph = graph,
         .state = {.gaugeHistory = history,
                   .gaugeType = 0,
                   .gaugeMaximum = 100.0F,
                   .gaugeBorder = 50.0F,
                   .gaugeSupported = true,
                   .gaugeRevision = revision},
         .geometry = geometry,
         .viewport = viewport(),
         .elapsedMillis = 1'500,
         .maximumCommands = 2,
         .maximumPrimitiveVertices = 0,
         .cache = &cache});
  };

  const auto first = render(firstHistory, 1);
  const auto changed = render(secondHistory, 2);
  const auto stats = cache.stats();
  const auto *firstShape = first.commands.size() == 2
                               ? generatedTexture(first.commands[1])
                               : nullptr;
  const auto *changedShape = changed.commands.size() == 2
                                 ? generatedTexture(changed.commands[1])
                                 : nullptr;
  expect(firstShape && changedShape && !first.failure && !changed.failure &&
             firstShape->texture.contentRevision !=
                 changedShape->texture.contentRevision &&
             stats.rasterizations == 3 && stats.alphaScans == 3 &&
             stats.reuses == 1,
         "only the gauge shape Pixmap refreshes on each published history "
         "revision when the gauge type is unchanged");
}

void testGeneratedGaugeCacheRefreshesForCourseSectionChanges() {
  SkinGeneratedTextureCache cache;
  SkinGaugeGraphObject graph;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 20.0, .height = 10.0};
  const std::array<float, 4> history{20.0F, 40.0F, 60.0F, 80.0F};
  const std::array<std::size_t, 1> sections{2};
  const auto render = [&](std::span<const std::size_t> sectionOffsets) {
    return renderSkinGaugeGraph(
        {.sourceObject = 43,
         .authoredOrdinal = 44,
         .graph = graph,
         .state = {.gaugeHistory = history,
                   .gaugeHistorySections = sectionOffsets,
                   .gaugeType = 0,
                   .gaugeMaximum = 100.0F,
                   .gaugeBorder = 50.0F,
                   .gaugeSupported = true,
                   .gaugeRevision = 1},
         .geometry = geometry,
         .viewport = viewport(),
         .elapsedMillis = 1'500,
         .maximumCommands = 2,
         .maximumPrimitiveVertices = 0,
         .cache = &cache});
  };

  const auto withoutSections = render({});
  const auto withSections = render(sections);
  const auto *firstShape = withoutSections.commands.size() == 2
                               ? generatedTexture(withoutSections.commands[1])
                               : nullptr;
  const auto *sectionedShape = withSections.commands.size() == 2
                                   ? generatedTexture(withSections.commands[1])
                                   : nullptr;
  const auto stats = cache.stats();
  expect(firstShape && sectionedShape && !withoutSections.failure &&
             !withSections.failure &&
             firstShape->texture.contentRevision !=
                 sectionedShape->texture.contentRevision &&
             generatedRgba(*sectionedShape, 5, 0) == 0xffffffffU &&
             stats.rasterizations == 3 && stats.reuses == 1,
         "gauge Pixmap cache includes course stage boundaries in its content "
         "identity");
}

std::array<SkinJudgeWindow, 5> generatedJudgeWindows() {
  return {{{.minimumTimingMillis = -5, .maximumTimingMillis = 5},
           {.minimumTimingMillis = -10, .maximumTimingMillis = 10},
           {.minimumTimingMillis = -20, .maximumTimingMillis = 20},
           {.minimumTimingMillis = -30, .maximumTimingMillis = 30},
           {.minimumTimingMillis = -50, .maximumTimingMillis = 50}}};
}

void testGeneratedPixmapWidgetsMatchSourceLayersAndPixels() {
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 100.0, .height = 50.0};

  SkinBpmGraphObject bpm;
  const std::array<SkinBpmGraphPoint, 2> bpmSeries{{
      {.chartTimeMicros = 0, .graphSpeed = 120.0, .emitsGraphPoint = true},
      {.chartTimeMicros = 1'000'000,
       .graphSpeed = 180.0,
       .emitsGraphPoint = true}}};
  const auto bpmResult = renderSkinBpmGraph(
      {.sourceObject = 1, .authoredOrdinal = 2, .graph = bpm,
       .state = {.bpmSeries = bpmSeries, .mainBpm = 120.0},
       .geometry = geometry, .viewport = viewport(), .elapsedMillis = 1'000,
       .maximumCommands = 1, .maximumPrimitiveVertices = 0});
  const auto *bpmTexture = bpmResult.commands.size() == 1
                               ? generatedTexture(bpmResult.commands[0])
                               : nullptr;
  expect(!bpmResult.failure && bpmTexture != nullptr &&
             bpmResult.primitiveVertices == 0 &&
             bpmTexture->key.layer == SkinGeneratedTextureLayer::Primary,
         "BPM Pixmap is one cached generated texture command");

  SkinGaugeGraphObject gauge;
  const std::array<float, 3> history{20.0F, 60.0F, 40.0F};
  const auto gaugeResult = renderSkinGaugeGraph(
      {.sourceObject = 2, .authoredOrdinal = 3, .graph = gauge,
       .state = {.gaugeHistory = history, .gaugeType = 0,
                 .gaugeMaximum = 100.0F, .gaugeBorder = 50.0F,
                 .gaugeSupported = true},
       .geometry = geometry, .viewport = viewport(), .elapsedMillis = 1'500,
       .maximumCommands = 2, .maximumPrimitiveVertices = 0});
  expect(!gaugeResult.failure && gaugeResult.commands.size() == 2 &&
             generatedTexture(gaugeResult.commands[0]) != nullptr &&
             generatedTexture(gaugeResult.commands[1]) != nullptr &&
             generatedTexture(gaugeResult.commands[0])->key.layer ==
                 SkinGeneratedTextureLayer::Background &&
             generatedTexture(gaugeResult.commands[1])->key.layer ==
                 SkinGeneratedTextureLayer::Shape,
         "Gauge preserves separate cached background and shape Pixmaps");

  const std::array<SkinNormalDistribution, 1> distribution{{
      SkinNormalDistribution{1, 1, 0, 0, 0, 0, 0}}};
  SkinGameplayGraphStateView noteState;
  noteState.normalDistribution = distribution;
  SkinNoteDistributionGraphObject graph;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 5.0, .height = 100.0};
  const auto note = renderSkinNoteDistributionGraph(
      {.sourceObject = 3, .authoredOrdinal = 4, .graph = graph,
       .state = noteState, .geometry = geometry, .viewport = viewport(),
       .elapsedMillis = 500, .maximumCommands = 3,
       .maximumPrimitiveVertices = 0});
  expect(!note.failure && note.commands.size() == 2 &&
             generatedTexture(note.commands[0]) != nullptr &&
             generatedTexture(note.commands[1]) != nullptr &&
             generatedRgba(*generatedTexture(note.commands[1]), 0, 0) ==
                 0x44ff44ffU &&
             generatedRgba(*generatedTexture(note.commands[1]), 0, 5) ==
                 0x228822ffU,
         "Note distribution precomposes ordered chips into its shape Pixmap");
}

void testTimingDistributionKeepsOneMillisecondPerSourcePixel() {
  SkinTimingDistributionGraphObject graph;
  graph.width = 12;
  graph.lineWidth = 3;
  graph.graphRgba = 0x112233ffU;
  graph.judgeRgba.fill(0U);
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 12.0, .height = 10.0};
  const std::array<int, 9> distribution{0, 0, 0, 0, 0, 1, 0, 0, 0};
  const auto rendered = renderSkinTimingDistributionGraph(
      {.sourceObject = 31,
       .authoredOrdinal = 32,
       .graph = graph,
       .state = {.timingDistribution = distribution,
                 .timingDistributionCenter = 4},
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 1,
       .maximumPrimitiveVertices = 0});
  const auto *texture = rendered.commands.size() == 1
                            ? generatedTexture(rendered.commands.front())
                            : nullptr;
  expect(!rendered.failure && texture != nullptr &&
             generatedRgba(*texture, 3, 9) == graph.graphRgba,
         "timing distribution lineWidth scales the source Pixmap instead of "
         "aggregating or relocating millisecond buckets");
}

void testGeneratedPixmapHitErrorTimingAndZeroAlphaContracts() {
  SkinHitErrorVisualizerObject hit;
  hit.width = 11;
  hit.judgeWidthMillis = -1;
  hit.lineWidth = 1;
  hit.windowLength = 1;
  hit.hitErrorMode = true;
  hit.emaMode = 0;
  hit.centerRgba = 0xffffff80U;
  hit.judgeRgba.fill(0xff000080U);
  auto recent = emptySkinRecentJudgeTimings();
  recent[0] = 0;
  AuthoredDestinationGeometry geometry;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 11.0, .height = 2.0};
  const auto rendered = renderSkinHitErrorVisualizer(
      {.sourceObject = 4, .authoredOrdinal = 5, .visualizer = hit,
       .state = {.judgeWindows = generatedJudgeWindows(),
                 .recentJudgeTimingsMillis = recent,
                 .recentJudgeTimingIndex = 0},
       .geometry = geometry, .viewport = viewport(),
       .maximumCommands = 1, .maximumPrimitiveVertices = 0});
  const auto *hitTexture = rendered.commands.size() == 1
                               ? generatedTexture(rendered.commands[0])
                               : nullptr;
  expect(!rendered.failure && hitTexture != nullptr &&
             generatedRgba(*hitTexture, 5, 0) == 0x80808080U,
         "negative judge width remains drawable and uses the ordered reversed "
         "clamp before Pixmap clipping");

  SkinTimingVisualizerObject timing;
  timing.centerRgba = 0U;
  timing.judgeRgba.fill(0U);
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 301.0, .height = 20.0};
  const auto timingResult = renderSkinTimingVisualizer(
      {.sourceObject = 5, .authoredOrdinal = 6, .visualizer = timing,
       .state = {}, .geometry = geometry, .viewport = viewport(),
       .maximumCommands = 1, .maximumPrimitiveVertices = 0});
  const auto *timingTexture = timingResult.commands.size() == 1
                                  ? generatedTexture(timingResult.commands[0])
                                  : nullptr;
  expect(!timingResult.failure && timingTexture != nullptr &&
             generatedRgba(*timingTexture, 0, 0) == 0x0000003eU,
         "timing grid uses the pinned 0x3f input alpha and gdx2d SourceOver "
         "stores its exact transparent-canvas result");

  SkinNormalDistribution emptyDistribution{};
  const std::array<SkinNormalDistribution, 1> emptyData{emptyDistribution};
  SkinGameplayGraphStateView noteState;
  noteState.normalDistribution = emptyData;
  SkinNoteDistributionGraphObject transparentGraph;
  transparentGraph.backgroundTextureOff = true;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 5.0, .height = 100.0};
  geometry.rgba[3] = 0.5F / 255.0F;
  const auto invisible = renderSkinNoteDistributionGraph(
      {.sourceObject = 6, .authoredOrdinal = 7, .graph = transparentGraph,
       .state = noteState, .geometry = geometry, .viewport = viewport(),
       .elapsedMillis = 500, .startMillis = 0, .maximumCommands = 0,
       .maximumPrimitiveVertices = 0});
  expect(!invisible.failure && invisible.commands.empty(),
         "post-modulation alpha-zero generated layers consume no command budget");

  geometry.rgba[3] = 0.001F;
  geometry.rect = {.x = 0.0, .y = 0.0, .width = 20.0, .height = 20.0};
  const std::array<SkinBpmGraphPoint, 2> bpmSeries{{
      {.chartTimeMicros = 0,
       .graphSpeed = 120.0,
       .emitsGraphPoint = true},
      {.chartTimeMicros = 1'000'000,
       .graphSpeed = 120.0,
       .emitsGraphPoint = true}}};
  const auto invisibleBpm = renderSkinBpmGraph(
      {.sourceObject = 7,
       .authoredOrdinal = 8,
       .graph = SkinBpmGraphObject{},
       .state = {.bpmSeries = bpmSeries, .mainBpm = 120.0},
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 0,
       .maximumPrimitiveVertices = 0});
  const std::array<float, 2> gaugeHistory{20.0F, 90.0F};
  const auto invisibleGauge = renderSkinGaugeGraph(
      {.sourceObject = 8,
       .authoredOrdinal = 9,
       .graph = SkinGaugeGraphObject{},
       .state = generatedGaugeState(gaugeHistory),
       .geometry = geometry,
       .viewport = viewport(),
       .elapsedMillis = 1'500,
       .maximumCommands = 0,
       .maximumPrimitiveVertices = 0});
  SkinHitErrorVisualizerObject faintHit;
  faintHit.width = 11;
  faintHit.windowLength = 1;
  faintHit.hitErrorMode = false;
  faintHit.emaMode = 0;
  faintHit.centerRgba = 0xffffff01U;
  geometry.rgba[3] = 0.5F;
  const auto invisibleHit = renderSkinHitErrorVisualizer(
      {.sourceObject = 9,
       .authoredOrdinal = 10,
       .visualizer = faintHit,
       .state = {},
       .geometry = geometry,
       .viewport = viewport(),
       .maximumCommands = 0,
       .maximumPrimitiveVertices = 0});
  expect(!invisibleBpm.failure && invisibleBpm.commands.empty() &&
             !invisibleGauge.failure && invisibleGauge.commands.empty() &&
             !invisibleHit.failure && invisibleHit.commands.empty(),
         "BPM, gauge, and hit-error generated Pixmaps also suppress packed "
         "post-tint alpha zero before budget admission");
}

void testDesktopAndIpadFitCommandFixtures() {
  const nlohmann::json requiredCoverage = {"Image",
                                           "Number",
                                           "Float",
                                           "Text",
                                           "Slider",
                                           "Graph",
                                           "Gauge",
                                           "Judge",
                                           "Note.Normal",
                                           "Note.Invisible",
                                           "Note.Mine",
                                           "Note.Processed",
                                           "Note.LN.Active",
                                           "Note.LN.Inactive",
                                           "Note.CN",
                                           "Note.HCN.Active",
                                           "Note.HCN.Inactive",
                                           "Note.HCN.Damaged",
                                           "Note.HCN.Reactive",
                                           "Line.Group",
                                           "Line.Bpm",
                                           "Line.Stop",
                                           "Line.Time",
                                           "Note.Synthesized",
                                           "Cover.Hidden",
                                           "Cover.Lift",
                                           "BGA"};
  for (const std::string_view fixtureName : {
           "all_v1_objects_1280x720.json",
           "all_v1_objects_ipad_fit.json",
       }) {
    const fs::path fixturePath = fs::path(ASOBMASHOW_SOURCE_DIR) /
                                 "tests/fixtures/beatoraja_skin/commands" /
                                 fixtureName;
    std::ifstream fixtureInput(fixturePath, std::ios::binary);
    nlohmann::json fixture;
    fixtureInput >> fixture;
    expect(fixture.value("schema", "") == "asobmashow.skin.commands.v1" &&
               fixture.at("coverage") == requiredCoverage,
           "external command fixture covers every v1 gameplay object role");
    const auto authored = fixture.at("authoredSize");
    const auto safe = fixture.at("safeBounds");
    const auto playViewport =
        evaluatePlaySkinViewport({.width = authored.at(0).get<double>(),
                                  .height = authored.at(1).get<double>()},
                                 {.x = safe.at(0).get<double>(),
                                  .y = safe.at(1).get<double>(),
                                  .width = safe.at(2).get<double>(),
                                  .height = safe.at(3).get<double>()},
                                 {});
    const auto result = evaluateAllV1Fixture(playViewport);
    expect(result.submitReady.has_value(),
           "all-v1 fixture scenario evaluates atomically");
    if (!result.submitReady) {
      for (const auto &diagnostic : result.diagnostics) {
        std::cerr << "Fixture diagnostic for " << fixtureName << ": "
                  << diagnostic.code << " " << diagnostic.message << '\n';
      }
      continue;
    }
    const auto canonical = fixtureCommandBuffer(*result.submitReady);
    const std::string digest = file_checksum::sha256(canonical.dump());
    std::map<std::string, std::size_t> payloadCounts{
        {"quad", 0}, {"glyph", 0}, {"primitive", 0}, {"bga", 0}};
    for (const auto &command : canonical.at("commands")) {
      ++payloadCounts.at(command.at("payload").at("type").get<std::string>());
    }
    if (fixture.value("canonicalSha256", "") != digest) {
      std::cerr << "Fixture digest for " << fixtureName << ": " << digest
                << " commands=" << result.submitReady->commands.size()
                << " batches=" << result.submitReady->adjacentBatches.size()
                << " payloads=" << nlohmann::json(payloadCounts).dump() << '\n';
    }
    expect(fixture.at("commandCount").get<std::size_t>() ==
                   result.submitReady->commands.size() &&
               fixture.at("batchCount").get<std::size_t>() ==
                   result.submitReady->adjacentBatches.size() &&
               fixture.at("payloadCounts") == nlohmann::json(payloadCounts) &&
               fixture.value("canonicalSha256", "") == digest,
           "external fixture hash covers exact payloads, vertices, UVs, "
           "colors, states, clips, source IDs, BGA viewport, and batches");
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--benchmark-text") {
    return benchmarkTextFrames();
  }
  testMusicSelectSongListLowersSelectedBarStateAndPublishesHit();
  testMusicSelectDistributionGraphLowersDescendingSourceSegments();
  testPomyuCharaSelectsPreparedTimersFramesAndOrderedLayers();
  testMovieCommandsPreserveTimingDestinationStateAndMixedOrdering();
  testStaticBuiltinFrameDoesNotRequireLuaRuntime();
  testCapturedFrameSerialMustMatchCallbacksAndProjection();
  testOffsetSentinelAndSourceAwarePrecedence();
  testDuplicateOffsetsApplyOnceWithoutDroppingUniqueOffsets();
  testCriticalFailureCannotExposePartialBuffer();
  testCriticalLuaCallbackFailureIsAlsoAtomic();
  testOptionalFailureSuppressesOnlyItsObject();
  testBuiltinImageStateAndOutOfRangeFallback();
  testDestinationConditionsStopAtFirstFalse();
  testHiddenImageStillSelectsSourceAfterRuntimeSuppression();
  testEmptyDestinationIsDroppedBeforeObjectStateResolution();
  testTimingDistributionGraphSkipsGameplayDestinationCallbacks();
  testTimingVisualizerSkipsResultDestinationCallbacks();
  testTimingDistributionGraphSkipsCourseResult();
  testProjectionOrdinalIrregularitiesNeverDiscardAGameplayFrame();
  testLargeProjectionDoesNotHitAnAppSpecificFrameLimit();
  testBindingAndDisabledLookupsStayLogarithmicAtModelLimits();
  testDenseBindingLookupAndSparseObjectIds();
  testImageCommandsPreserveOrderAndBatchOnlyAdjacentCompatibility();
  testNumberUsesSignedGlyphSetPaddingAndNegativeAlignmentShift();
  testFloatTruncatesAndUsesPositiveAlignmentShift();
  testZeroCycleNumericSpriteDoesNotConsultItsTimer();
  testFalseDestinationSkipsNumericSourceTimerAfterValueLookup();
  testLuaNumericStringsMatchPinnedParser();
  testLuaFractionalNumberUsesPinnedIntegerCoercion();
  testLuaFloatFormattingAcrossArithmeticBoundaries();
  testLuaNumericTextUsesPinnedFormatting();
  testRepeatedTextKeepsValuesAtlasChecksAndLineBreaksCurrent();
  testTextUsesPreparedMetricsKerningAndAtlasUvs();
  testScalableTextCombinesOnlyAvailableVariations();
  testBitmapTextUsesPinnedScaleShadowAndDistanceFieldState();
  testDistanceFieldTextAddsStandardFallbackColorOverlay();
  testLr2ImageTextUsesHeightMarginAlignmentShrinkAndMissingNoDraw();
  testPracticePositiveViewportStagesMutationAndDrawsNothing();
  testPracticeZeroRendersPinnedLegacyFallbackAndSelectedGraph();
  testLegacyPracticeDistinguishesPopnFiveKeyHelp();
  testPracticeWithoutAuthoredObjectUsesBgaLegacyFallback();
  testAuthoredPracticeSuppressesBgaThroughoutPracticeMode();
  testLegacyPracticeCachesEachGraphTypeIndependently();
  testTextVerticalPlacementMatchesPinnedBitmapFontBaseline();
  testMissingTextGlyphHonorsCriticalityWithoutPartialCommands();
  testSelectorCompatibilitySkipsTransientlyMissingGlyphs();
  testFalseDestinationSkipsTextValueCallback();
  testCompatibilityHiddenTextStillUpdatesFollowingImage();
  testFontTextUsesRetainedBlendAcrossObjectsAndFrames();
  testTransparentMusicSelectLevelDoesNotChangeRetainedFontBlend();
  testCompatibilityFontsSelectTheirOwnSamplingPaths();
  testLr2ImageFontSplitsMixedGlyphFiltersWithoutReordering();
  testCompatibilityImageUsesBeatorajaBilinearFilter();
  testMouseRectUsesAuthoredOriginAndViewportBeforeRotationAndStretch();
  testMusicSelectLevelMouseRectUsesItsRowPrepareOffset();
  testMusicSelectHiddenTextStillUpdatesFollowingImage();
  testMusicSelectHiddenImageStillUpdatesSourceTimer();
  testMusicSelectNullNumberSkipsDestinationCallback();
  testNonvisualDrawsStillSetFontBlend();
  testWarmedTextStillHonorsRemainingFrameGlyphBudget();
  testTextGlyphLimitFailsBeforePublishingACommand();
  testTextAlignmentWrappingAndShrinkUsePreparedAdvances();
  testTextWordWrapAndMultilineTruncateMatchGlyphLayoutBoundaries();
  testFalseDestinationSkipsSliderAndGraphSourceAndValueCallbacks();
  testSliderSourceTimerPrecedesValueAndZeroCycleSkipsTimer();
  testSliderDirectionsMoveBeforeSharedProjection();
  testNonCardinalSliderDirectionDrawsWithoutMotion();
  testGraphCropsLeftOrBottomWithJavaTruncation();
  testBuiltinReferenceGraphUsesPreparedSystemImageAndPinnedCrop();
  testNegativeDestinationRendersPreparedSystemImage();
  testBuiltinReferenceGraphKeepsCollapsedOnePixelCropDrawable();
  testUnavailableBuiltinReferenceSkipsRateLookup();
  testExplicitSliderAndGraphRatesRemainUnclamped();
  testNegativeGraphsUseAbsoluteIntrinsicSizeForStretching();
  testExtremeFiniteSliderAndGraphRatesFailWithoutPublishing();
  testSliderAndGraphRatesRoundAtTheJavaFloatBoundary();
  testIntegerGraphRatesUsePinnedFloatSubtractionOrder();
  testDescendingIntegerGraphRatesUsePinnedDirection();
  testIntegerGraphOverflowRangeDoesNotRejectTheFrame();
  testGaugeMapsFamiliesRolesAndPartGeometry();
  testResultGaugeRevealCapsAtTheFinalGaugeValue();
  testGaugeSegmentSelectionRoundsAtJavaFloatBoundary();
  testGaugeAnimationUsesStrictDeadlineAndFlickerOverlayOrder();
  testHiddenGaugeStillAdvancesAndDirectDrawIgnoresImageTransforms();
  testGaugeAnimationStateResetsWhenSessionChangesInSameModelStorage();
  testGaugeRandomUsesBoundedSessionSourceAndFailsAtomically();
  testJudgeLowersRelativeComboBeforeShiftedImage();
  testJudgeWithoutWrapperDestinationRendersChildren();
  testJudgeMaxGaugeFallsBackImageAndDetailIndependently();
  testHiddenJudgeStillPreparesChildrenInPinnedCallbackOrder();
  testCriticalJudgeRequiresSupportedState();
  testFiveKeySkinsTranslateChartLanesForNotesAndGhosts();
  testNoteLongNoteAndLineCommandsPreserveMergedProjectionOrder();
  testLiveScrollUnitsUseSkinLaneHeightAndHispeed();
  testLiftUsesPinnedSharedLaneOriginAndScrollHeight();
  testPmsDst2DescentUsesNormalSpriteAndNoHispeed();
  testEveryLongNoteBodyStateUsesItsDistinctVisualRole();
  testProjectedLineEmitsEveryLaneGroupAndIgnoresNestedClip();
  testSynthesizedNoteFallbacksHonorMarkProcessedNote();
  testHiddenAndLiftCoversApplyDisappearLineClipping();
  testUnclippedCoverUsesProjectedSkinResolutionScissor();
  testHiddenCoverStillSelectsSourceAfterRuntimeSuppression();
  testBgaEmitsOneRoleFreePreStretchCommand();
  testTimersProbeThenReadAndTruncateMillisecondsIndependently();
  testTimerProbeOnKeepsIndependentSentinelValueReadActive();
  testNoteExpansionUsesCapturedQuarterNotePhase();
  testNoteLineCallbacksRunAfterTopLevelPreparationAndOnlyWhenDrawable();
  testHiddenNoteStillPreparesEveryLaneSourceInPinnedOrder();
  testSoftwarePixmapMatchesPinnedGdx2dCompositing();
  testGeneratedBpmPixmapPreservesSourceRasterRevealAndIntegration();
  testAuthoredNoteDistributionUsesActivePracticeRangeAndSpeed();
  testGeneratedGaugePixmapPreservesLayersCrossingAndBudget();
  testGeneratedCourseGaugePixmapMarksStageBoundaries();
  testGeneratedNotePixmapPreservesPmsOrderGapsCursorAndFloatReveal();
  testGeneratedHitErrorPixmapPreservesEmaAndDestinationState();
  testGeneratedTimingPixmapPreservesBandsLinesAndZeroAlphaBudget();
  testTimingRecentLinesUseExplicitColorZeroAngleAndPerLineStretch();
  testGeneratedPixmapCacheBoundsCpuBeforeAllocationAndHonorsCadence();
  testGeneratedGaugeCacheRefreshesEveryPublishedHistoryRevision();
  testGeneratedGaugeCacheRefreshesForCourseSectionChanges();
  testGeneratedPixmapWidgetsMatchSourceLayersAndPixels();
  testTimingDistributionKeepsOneMillisecondPerSourcePixel();
  testGeneratedPixmapHitErrorTimingAndZeroAlphaContracts();
  testDesktopAndIpadFitCommandFixtures();
  return music_select_runtime_ledger_assertions::finish(
      argc, argv, "skin_draw_command_tests", failures,
      "skin draw command assertion(s) failed",
      "skin draw command tests passed");
}
