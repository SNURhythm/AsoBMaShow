#pragma once

#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>
#include "VideoFrameLayout.h"
#include "VideoMemoryBudget.h"
#include "HardwareVideoFrame.h"
#include "../utils/Stopwatch.h"
#include "../rendering/common.h"
#include <thread>
#include <atomic>
#include <condition_variable>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

// Captured from the rendering caches on the owner thread. Background music
// video loaders copy these non-owning handles without mutating those caches.
struct VideoRenderResources {
  VideoRenderResources();
  bgfx::UniformHandle s_texY = BGFX_INVALID_HANDLE;
  bgfx::UniformHandle s_texU = BGFX_INVALID_HANDLE;
  bgfx::UniformHandle s_texV = BGFX_INVALID_HANDLE;
  bgfx::ProgramHandle fullscreenProgram = BGFX_INVALID_HANDLE;
  bgfx::ProgramHandle tintedFullscreenProgram = BGFX_INVALID_HANDLE;
  bgfx::ProgramHandle tintedNativeFullscreenProgram = BGFX_INVALID_HANDLE;
  bgfx::UniformHandle fullscreenTint = BGFX_INVALID_HANDLE;
  bgfx::ProgramHandle embeddedProgram = BGFX_INVALID_HANDLE;
  bgfx::ProgramHandle nativeFullscreenProgram = BGFX_INVALID_HANDLE;
  bgfx::ProgramHandle nativeEmbeddedProgram = BGFX_INVALID_HANDLE;
  std::array<bgfx::UniformHandle, 3> videoColorUniforms{
      bgfx::UniformHandle{bgfx::kInvalidHandle},
      bgfx::UniformHandle{bgfx::kInvalidHandle},
      bgfx::UniformHandle{bgfx::kInvalidHandle}};
};

class VideoPlayer : private VideoRenderResources {
public:
  enum class MemoryPressureMode { PreserveActive, DiscardIdle };

  class DecodeBatch {
  public:
    explicit DecodeBatch(VideoPlayer &player);
    ~DecodeBatch();
    DecodeBatch(const DecodeBatch &) = delete;
    DecodeBatch &operator=(const DecodeBatch &) = delete;
    DecodeBatch(DecodeBatch &&other) noexcept;
    DecodeBatch &operator=(DecodeBatch &&) = delete;

  private:
    VideoPlayer *player;
  };

  struct PreparedEmbeddedSubmission {
    video::EmbeddedYuvQuadLayout quad;
    std::uint64_t state = 0;
    std::optional<rendering::DrawableScissor> scissor;
    bgfx::ProgramHandle program = BGFX_INVALID_HANDLE;
    std::array<bgfx::TextureHandle, 3> textures{
        bgfx::TextureHandle{bgfx::kInvalidHandle},
        bgfx::TextureHandle{bgfx::kInvalidHandle},
        bgfx::TextureHandle{bgfx::kInvalidHandle}};
    std::array<bgfx::UniformHandle, 3> samplers{
        bgfx::UniformHandle{bgfx::kInvalidHandle},
        bgfx::UniformHandle{bgfx::kInvalidHandle},
        bgfx::UniformHandle{bgfx::kInvalidHandle}};
    bgfx::TransientVertexBuffer vertexBuffer{};
    bgfx::TransientIndexBuffer indexBuffer{};
    std::optional<std::array<std::array<float, 4>, 3>> colorRows;
  };

  struct LoadLimits {
    int maximumDimension = std::numeric_limits<std::uint16_t>::max();
    std::size_t maximumRgbaBytes = std::numeric_limits<std::size_t>::max();
    std::size_t maximumDecodedBytes = std::numeric_limits<std::size_t>::max();
    bool requirePreallocationBounds = false;
  };

  VideoPlayer(Stopwatch *stopwatch);
  VideoPlayer(Stopwatch *stopwatch, const VideoRenderResources &resources);
  ~VideoPlayer();
  VideoPlayer(const VideoPlayer &) = delete;
  VideoPlayer &operator=(const VideoPlayer &) = delete;
  VideoPlayer(VideoPlayer &&) = delete;
  VideoPlayer &operator=(VideoPlayer &&) = delete;

  bool loadVideo(const std::string &videoPath, std::atomic<bool> &isCancelled);
  bool loadVideo(const std::string &videoPath, std::atomic<bool> &isCancelled,
                 const LoadLimits &limits);
  void update();
  [[nodiscard]] bool hasPendingPresentation() const;
  void render(bgfx::ViewId viewId, float viewX, float viewY, float viewWidth,
              float viewHeight) const;
  [[nodiscard]] bool renderComplete(bgfx::ViewId viewId, float viewX,
      float viewY, float viewWidth, float viewHeight) const;
  [[nodiscard]] std::uint64_t contentIdentity() const noexcept;
  [[nodiscard]] bool renderFullscreenTinted(
      bgfx::ViewId viewId, float viewX, float viewY, float viewWidth,
      float viewHeight, float brightness) const;
  void renderEmbedded(
      bgfx::ViewId viewId, const video::EmbeddedYuvQuadLayout &quad,
      std::uint64_t state,
      std::optional<rendering::DrawableScissor> scissor = std::nullopt) const;
  [[nodiscard]] std::optional<PreparedEmbeddedSubmission>
  prepareEmbeddedSubmission(
      const video::EmbeddedYuvQuadLayout &quad, std::uint64_t state,
      std::optional<rendering::DrawableScissor> scissor = std::nullopt) const;
  [[nodiscard]] static const bgfx::VertexLayout &
  embeddedVertexLayout() noexcept;
  void commitPreparedEmbedded(
      PreparedEmbeddedSubmission &submission) const noexcept;
  void submitPreparedEmbedded(
      bgfx::ViewId viewId,
      const PreparedEmbeddedSubmission &submission) const noexcept;
  void play();
  void playFrom(int64_t micro);
  void pause();
  void stop();
  void seek(int64_t micro);
  void setDecodeSuspended(bool suspended);
  void handleMemoryPressure(MemoryPressureMode mode);
  long long getDurationMicros() const;
  int getFrameWidth() const { return videoFrameWidth; }
  int getFrameHeight() const { return videoFrameHeight; }
  std::size_t getReservedDecodedBytes() const noexcept {
    return reservedDecodedBytes;
  }
  // float fps = 60.0f;

private:
  std::atomic<bool> isEOF = false;
  Stopwatch *stopwatch;
  std::atomic<bool> isPlaying{false};
  std::atomic<bool> isPaused{false};
  std::atomic<bool> predecodingActive{false};
  std::atomic<bool> decodeSuspended{false};
  std::atomic<std::size_t> decodeBatchDepth{0};
  std::atomic<std::uint64_t> decodeGeneration{0};
  std::thread predecodeThread;

  // Only set during synchronous open/probe, before a decoder thread exists.
  const std::atomic_bool *openingCancellation = nullptr;
  AVFormatContext *formatContext = nullptr;
  AVCodecContext *codecContext = nullptr;
  SwsContext *swsContext = nullptr;
  int videoStreamIndex = -1;
  mutable std::mutex videoMutex;

  std::vector<AVFrame *> frameBuffer; // Fixed-size ring buffer
  std::atomic<size_t> bufferHead = 0;
  std::atomic<size_t> bufferTail = 0;
  static constexpr std::size_t maxBufferSize = 3;
  static constexpr std::size_t maxRecyclePoolSize = 2;
  std::atomic<size_t> bufferSize = 0;
  std::condition_variable freeSpace;
  mutable std::mutex bufferMutex; // Protect ring buffer operations

  long long startTime;       // Start time for playback
  double lastFramePTS = 0.0; // Last decoded frame's PTS for synchronization
  double seekPositionSeconds = 0.0; // Protected by videoMutex.

  std::mutex eofMutex;
  std::condition_variable eofCV; // Condition variable for eof signaling

  void unloadVideo();
  void destroyVideoTextures();
  void predecodeFrames();
  void stopPredecoding();

  bool updateVideoTexture(int width, int height);
  bool restartSoftwareDecoder();
  mutable std::mutex videoFrameMutex;

  int videoFrameWidth;
  int videoFrameHeight;
  bool hasVideoFrame;
  std::uint64_t presentedContentIdentity = 0; // Protected by videoFrameMutex.
  std::size_t reservedDecodedBytes = 0;

  bool renderFullscreen(bgfx::ViewId viewId, float viewX, float viewY,
                        float viewWidth, float viewHeight,
                        std::optional<float> brightness) const;
  video::HardwareVideoTextures hardwareTextures;
  bool presentingHardwareFrame = false;
  bool hardwareDecoderConfigured = false;
  std::atomic<bool> softwareFallbackRequested{false};

  int64_t startPTS = 0;
  unsigned int getPrecisePosition();
  bgfx::TextureHandle videoTextureY = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle videoTextureU = BGFX_INVALID_HANDLE;
  bgfx::TextureHandle videoTextureV = BGFX_INVALID_HANDLE;

  std::vector<AVFrame *> recyclePool;
  std::mutex recycleMutex;
  bool retainRecycledBuffers = true; // Protected by recycleMutex.
  AVFrame *getRecycledFrame();
  void recycleFrame(AVFrame *frame);
};
