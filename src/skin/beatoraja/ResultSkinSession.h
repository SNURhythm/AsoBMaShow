#pragma once

#include "GameplaySkinDocumentLoader.h"
#include "LuaSkinAudioHost.h"
#include "ResultSkinStateBridge.h"
#include "Skin2DRenderer.h"
#include "SkinMovieCatalog.h"
#include "SkinResourceCatalog.h"

#include "../SkinStoragePaths.h"
#include "../package/SkinActivationCommitStore.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct RenderContext;

namespace rendering { class SkinQuadBatchRenderer; class SkinQuadBatchBackend; }

namespace skin {

[[nodiscard]] bool resultSkinInputAvailable(int inputMillis,
                                            long long eventMicros) noexcept;

struct ResultSkinSessionContext {
  // Decide (6), Result (7) and Course Result (15) share the non-play
  // renderer. Zero is retained for older result callers only.
  int expectedSkinType = 0;
  SkinProfileId profileId;
  SkinStorageRoots storageRoots;
  SkinResourcePreparationService &resourcePreparation;
  // Beatoraja runs configured Lua against the active result MainState. Keep
  // the immutable result data available for that one-time configured phase.
  ResultSkinData initialData;
  std::shared_ptr<SkinTextureDevice> textureDevice;
  std::shared_ptr<SkinMovieDevice> movieDevice;
  SkinBuiltinImageReader builtinImageReader;
  image_decode::DecodedImageCache *builtinImageCache = nullptr;
  std::function<std::string(const std::filesystem::path &)> builtinImageCacheKey;
  std::shared_ptr<LuaSkinAudioBackend> audioBackend;
  std::shared_ptr<SkinLiveResourceCounters> liveResourceCounters;
  std::function<LuaSkinLegacyInputGeneration()> captureLegacyInputGeneration;
  SkinSafetyPolicy safetyPolicy{};
  std::stop_token stop;
  rendering::SkinQuadBatchBackend *quadBackend = nullptr;
  std::unique_ptr<LuaSkinHttpTransport> httpTransport;
  bool externalActionsEnabled = true;
  std::function<bool(std::string_view)> openBrowser;
};

struct ResultSkinSessionCreateResult {
  std::unique_ptr<class ResultSkinSession> session;
  std::vector<SkinDiagnostic> diagnostics;
};

struct ResultSkinAudioVolumeWrite {
  int selector = 0;
  float value = 1.0F;
};

class ResultSkinSession final {
public:
  static ResultSkinSessionCreateResult create(ValidatedSkinActivation,
                                              ResultSkinSessionContext);
  ~ResultSkinSession();
  void suspendAudio() noexcept;
  void resumeAudio() noexcept;
  void setPointerPosition(UiLogicalPoint) noexcept;

  ResultSkinSession(const ResultSkinSession &) = delete;
  ResultSkinSession &operator=(const ResultSkinSession &) = delete;

  [[nodiscard]] bool render(RenderContext &, const ResultSkinData &,
                            std::uint64_t frameSerial,
                            std::int64_t elapsedMillis);
  // Capture visuals without dispatching events/writers or replacing live hit geometry.
  [[nodiscard]] bool renderForExport(RenderContext &, const ResultSkinData &,
                                     std::uint64_t frameSerial,
                                     std::int64_t elapsedMillis);
  // Advance an isolated video's Lua state, suppressing external host actions.
  // The caller must provide a no-output audio backend when creating the session.
  [[nodiscard]] bool renderForVideoExport(RenderContext &, const ResultSkinData &,
                                          std::uint64_t frameSerial,
                                          std::int64_t elapsedMillis);
  [[nodiscard]] bool
  requiresRuntimeStringRefresh(const ResultSkinData &) const;
  [[nodiscard]] bool refreshRuntimeStrings(const ResultSkinData &);
  // The final #RANDOM branch can change chart artwork independently of text.
  [[nodiscard]] bool refreshDecideResources(const ResultSkinData &);
  [[nodiscard]] std::vector<SkinDiagnostic> takeLastDiagnostics();
  [[nodiscard]] std::vector<int> takeQueuedBuiltinEventIds();
  [[nodiscard]] std::vector<ResultSkinAudioVolumeWrite>
  takeQueuedAudioVolumeWrites();
  [[nodiscard]] std::optional<float> takeQueuedRankingPosition();
  [[nodiscard]] bool queuePointerDown(UiLogicalPoint, long long eventMicros,
                                      PresentationUiHit *capturedHit = nullptr);
  [[nodiscard]] bool queuePointerMove(const PresentationUiHit &, UiLogicalPoint,
                                      long long eventMicros);
  [[nodiscard]] int inputMillis() const noexcept;
  [[nodiscard]] int sceneMillis() const noexcept;
  [[nodiscard]] int fadeoutMillis() const noexcept;
  [[nodiscard]] const SkinEntryId &entry() const noexcept;

private:
  std::optional<UiLogicalPoint> pointerUiPosition_;
  struct QueuedEventInvocation {
    SkinEventBindingId eventBinding{};
    std::array<int, 2> arguments{};
    std::size_t argumentCount = 0;
    long long eventMicros = 0;
  };
  struct QueuedWriterInvocation {
    SkinFloatWriterId writer{};
    double normalizedValue = 0.0;
  };

  ResultSkinSession(SkinRevisionLease, SkinEntryId,
                    ValidatedBeatorajaSkinModel, BeatorajaSkinConfiguration,
                    std::unique_ptr<LuaSkinRuntime>,
                    std::unique_ptr<SkinResourceCatalog>,
                    std::unique_ptr<SkinMovieCatalog>,
                    SkinProfileId, SkinStorageRoots,
                    SkinResourcePreparationService &,
                    std::shared_ptr<SkinTextureDevice>,
                    SkinBuiltinImageReader,
                    std::shared_ptr<SkinLiveResourceCounters>,
                    SkinSafetyPolicy, ViewportSettings,
                    std::vector<std::string> preparedRuntimeStrings);
  static LuaSkinEventExecutionResult executeHostEvent(
      void *, int, std::span<const int>) noexcept;
  [[nodiscard]] bool queueEvent(int, std::span<const int>, long long,
                                std::span<const int> resolutionPath = {});
  [[nodiscard]] bool queueEventBinding(SkinEventBindingId,
                                       std::span<const int>, long long,
                                       std::span<const int> resolutionPath = {});
  [[nodiscard]] bool queueWriterInvocation(const SkinWriterInvocation &);
  void reportUnsupportedEvent(int);
  [[nodiscard]] bool rebuildResources(const ResultSkinData &);

  SkinRevisionLease revision_;
  SkinEntryId entry_;
  ValidatedBeatorajaSkinModel model_;
  BeatorajaSkinConfiguration configuration_;
  std::unique_ptr<LuaSkinRuntime> runtime_;
  std::function<LuaSkinLegacyInputGeneration()> captureLegacyInputGeneration_;
  std::unique_ptr<SkinResourceCatalog> resources_;
  std::unique_ptr<SkinMovieCatalog> movies_;
  SkinProfileId profileId_;
  SkinStorageRoots storageRoots_;
  SkinResourcePreparationService *resourcePreparation_ = nullptr;
  std::shared_ptr<SkinTextureDevice> textureDevice_;
  SkinBuiltinImageReader builtinImageReader_;
  image_decode::DecodedImageCache *builtinImageCache_ = nullptr;
  std::function<std::string(const std::filesystem::path &)> builtinImageCacheKey_;
  std::map<int, std::filesystem::path> preparedDecideArtworkPaths_;
  // An option can inspect an image without drawing it. Unset means unused,
  // false means the skin requested an image that was missing or unreadable.
  std::array<std::optional<bool>, 3> decideArtworkAvailable_{};
  std::shared_ptr<SkinLiveResourceCounters> liveResourceCounters_;
  std::unique_ptr<ISkinGaugeRandomSource> gaugeRandom_;
  SkinSafetyPolicy safetyPolicy_{};
  ViewportSettings viewportSettings_{};
  Skin2DRenderer renderer_;
  std::unique_ptr<rendering::SkinQuadBatchRenderer> quadRenderer_;
  std::vector<SkinDiagnostic> lastDiagnostics_;
  std::vector<SkinDiagnostic> pendingDiagnostics_;
  std::optional<SkinInteractionLayout> publishedInteractionLayout_;
  std::vector<QueuedEventInvocation> queuedEventInvocations_;
  std::vector<int> queuedBuiltinEventIds_;
  std::vector<QueuedWriterInvocation> queuedWriterInvocations_;
  std::vector<ResultSkinAudioVolumeWrite> queuedAudioVolumeWrites_;
  std::optional<float> queuedRankingPosition_;
  std::array<std::optional<float>, 3> videoAudioVolumes_{};
  bool videoAudioInitialized_ = false;
  std::unordered_map<int, std::size_t> customEventLastDefinitionIndexes_;
  std::unordered_map<int, std::size_t> customTimerLastDefinitionIndexes_;
  std::unordered_map<int, std::int64_t> customTimerValues_;
  std::unordered_map<int, std::int64_t> customEventLastExecutionMicros_;
  std::unordered_set<int> reportedUnsupportedEventIds_;
  std::vector<std::string> preparedRuntimeStrings_;
  std::int64_t currentEventMicros_ = 0;
  bool suppressFrameActions_ = false;
  bool suppressExternalActions_ = false;
};

} // namespace skin
