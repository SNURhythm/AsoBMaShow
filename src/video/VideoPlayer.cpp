#include "VideoPlayer.h"
#include "VideoDecodeState.h"
#include "LocalMediaInput.h"
#include "VideoFrameLayout.h"
#include "HardwareVideoDecoder.h"
#include "../rendering/common.h"
#include "../rendering/ShaderManager.h"
#include "../rendering/UniformCache.h"
#include "../rendering/ContentIdentity.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <inttypes.h>
#include <utility>

#include <thread>

extern "C" {
#include <libavutil/display.h>
}

namespace {

video::DisplayGeometry displayGeometry(AVFormatContext *input, AVStream *stream,
                                       int width, int height) {
  video::DisplayGeometry display{width, height};
  const auto aspect = av_guess_sample_aspect_ratio(input, stream, nullptr);
  if (aspect.num > 0 && aspect.den > 0 && aspect.num != aspect.den) {
    // Keep exact display proportions in the integer layout API. The actual
    // textures and decoder allocation continue to use the coded dimensions.
    const auto scaled = static_cast<std::int64_t>(width) * aspect.num;
    const auto vertical = static_cast<std::int64_t>(height) * aspect.den;
    if (scaled % aspect.den == 0 && scaled / aspect.den <= UINT16_MAX) {
      display.width = static_cast<int>(scaled / aspect.den);
    } else {
      int w, h;
      av_reduce(&w, &h, scaled, vertical, UINT16_MAX);
      if (w > 0 && h > 0) {
        const int factor = std::max(1, std::min((height + h / 2) / h, UINT16_MAX / w));
        display.width = w * factor;
        display.height = h * factor;
      }
    }
  }
  const auto *codec = stream->codecpar;
  const auto *side = av_packet_side_data_get(codec->coded_side_data, codec->nb_coded_side_data,
                                              AV_PKT_DATA_DISPLAYMATRIX);
  if (side && side->size == 9 * sizeof(std::int32_t)) {
    const double turns = -av_display_rotation_get(
        reinterpret_cast<const std::int32_t *>(side->data)) / 90.0;
    if (std::isfinite(turns) && std::abs(turns - std::round(turns)) < 0.001) {
      display.clockwiseTurns = static_cast<unsigned>(std::lround(turns) + 4) % 4;
      if (display.clockwiseTurns % 2) std::swap(display.width, display.height);
    }
  }
  return display;
}

bool bindVideoQuad(rendering::QuadBounds bounds, const video::DisplayGeometry &display) {
  if (!display.clockwiseTurns) return rendering::bindTexturedQuad(bounds);
  const auto &layout = rendering::PosTexCoord0Vertex::ms_decl;
  if (!bounds.isFinite() || layout.getStride() != sizeof(rendering::PosTexCoord0Vertex)) return false;
  bgfx::TransientVertexBuffer vertices{};
  bgfx::TransientIndexBuffer indices{};
  if (!rendering::allocateTransientQuad(vertices, indices, layout)) return false;
  rendering::PosTexCoord0Vertex quad[] = {
      {bounds.left, bounds.bottom, 0, 0, 1}, {bounds.right, bounds.bottom, 0, 1, 1},
      {bounds.left, bounds.top, 0, 0, 0}, {bounds.right, bounds.top, 0, 1, 0}};
  for (auto &vertex : quad) display.sourceUv(vertex.u, vertex.v);
  constexpr std::uint16_t order[]{0, 1, 2, 1, 3, 2};
  std::memcpy(vertices.data, quad, sizeof(quad));
  std::memcpy(indices.data, order, sizeof(order));
  bgfx::setVertexBuffer(0, &vertices);
  bgfx::setIndexBuffer(&indices);
  return true;
}

struct EmbeddedYuvVertex {
  float x;
  float y;
  float z;
  float u;
  float v;
  std::uint32_t abgr;
};

const bgfx::VertexLayout &embeddedYuvVertexLayout() {
  static const bgfx::VertexLayout layout = [] {
    bgfx::VertexLayout value;
    value.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true)
        .end();
    return value;
  }();
  return layout;
}

std::uint8_t colorByte(float value) {
  return static_cast<std::uint8_t>(std::clamp(value, 0.0F, 1.0F) * 255.0F);
}

std::uint32_t packAbgr(const video::EmbeddedYuvQuadVertex &vertex) {
  const auto red = static_cast<std::uint32_t>(colorByte(vertex.r));
  const auto green = static_cast<std::uint32_t>(colorByte(vertex.g));
  const auto blue = static_cast<std::uint32_t>(colorByte(vertex.b));
  const auto alpha = static_cast<std::uint32_t>(colorByte(vertex.a));
  return (alpha << 24U) | (blue << 16U) | (green << 8U) | red;
}

bool canReferenceYuvFrame(const AVFrame &frame, int width, int height) {
  if (frame.format != AV_PIX_FMT_YUV420P || frame.width != width ||
      frame.height != height || frame.nb_extended_buf != 0 ||
      frame.opaque_ref != nullptr) return false;
  const auto layout = video::makeYuv420FrameLayout(
      width, height, frame.linesize[0], frame.linesize[1], frame.linesize[2]);
  const auto budget = video::videoDecodedMemoryLayout(width, height);
  if (!layout || !budget) return false;
  // Recycled references retain no pixel buffers. At most three queued frames,
  // one being uploaded and one being prepared share the existing six-frame
  // allowance, including any decoder padding retained by av_frame_ref.
  const auto maximumBytes = budget->alignedYuvFrameBytes *
      video::maximumResidentCpuYuvFrames / 5;
  std::size_t retainedBytes = 0;
  for (const auto *buffer : frame.buf) {
    if (!buffer) continue;
    if (buffer->size > maximumBytes - retainedBytes) return false;
    retainedBytes += buffer->size;
  }
  for (int i = 0; i < frame.nb_side_data; ++i) {
    const auto *side = frame.side_data[i];
    const auto bytes = side->buf ? std::max(side->size, side->buf->size) : side->size;
    if (bytes > maximumBytes - retainedBytes) return false;
    retainedBytes += bytes;
  }
  const std::uint32_t bytes[] = {layout->yBytes, layout->uBytes, layout->vBytes};
  for (int plane = 0; plane < 3; ++plane) {
    if (frame.linesize[plane] <= 0 || !frame.data[plane]) return false;
    bool contained = false;
    for (const auto *buffer : frame.buf) {
      if (!buffer) continue;
      const auto base = reinterpret_cast<std::uintptr_t>(buffer->data);
      const auto data = reinterpret_cast<std::uintptr_t>(frame.data[plane]);
      if (data >= base && data - base <= buffer->size &&
          bytes[plane] <= buffer->size - (data - base)) contained = true;
    }
    if (!contained) return false;
  }
  return true;
}

} // namespace

const bgfx::VertexLayout &VideoPlayer::embeddedVertexLayout() noexcept {
  return embeddedYuvVertexLayout();
}

VideoPlayer::VideoPlayer(Stopwatch *stopwatch)
    : VideoPlayer(stopwatch, VideoRenderResources{}) {}

VideoPlayer::VideoPlayer(Stopwatch *stopwatch, const VideoRenderResources &resources)
    : VideoRenderResources(resources), stopwatch(stopwatch),
      videoFrameWidth(0), videoFrameHeight(0), hasVideoFrame(false) {
  frameBuffer.resize(maxBufferSize, nullptr);
}

VideoRenderResources::VideoRenderResources() {
  auto &uniforms = rendering::UniformCache::getInstance();
  s_texY = uniforms.getSampler("s_texY");
  s_texU = uniforms.getSampler("s_texU");
  videoColorUniforms = {uniforms.getVec4("u_videoColor0"),
                        uniforms.getVec4("u_videoColor1"),
                        uniforms.getVec4("u_videoColor2")};
  try {
    fullscreenProgram = rendering::ShaderManager::getInstance().getProgram(
        "vs_yuvrgb.bin", "fs_video_nv12.bin");
    embeddedProgram = rendering::ShaderManager::getInstance().getProgram(
        "vs_skin_yuvrgb.bin", "fs_skin_video_nv12.bin");
  } catch (...) {
    fullscreenProgram = embeddedProgram = BGFX_INVALID_HANDLE;
  }
  if (bgfx::getRendererType() == bgfx::RendererType::Metal) {
    try {
      tintedFullscreenProgram = rendering::ShaderManager::getInstance().getProgram(
          "vs_yuvrgb.bin", "fs_video_nv12_tint.bin");
      fullscreenTint = uniforms.getVec4("u_tintColor");
    } catch (...) {
      tintedFullscreenProgram = BGFX_INVALID_HANDLE;
    }
  }
}

VideoPlayer::~VideoPlayer() { unloadVideo(); }

VideoPlayer::DecodeBatch::DecodeBatch(VideoPlayer &player) : player(&player) {
  std::lock_guard<std::mutex> lock(player.videoMutex);
  player.decodeBatchDepth.fetch_add(1, std::memory_order_acq_rel);
}

VideoPlayer::DecodeBatch::DecodeBatch(DecodeBatch &&other) noexcept
    : player(std::exchange(other.player, nullptr)) {}

VideoPlayer::DecodeBatch::~DecodeBatch() {
  if (player == nullptr) {
    return;
  }
  bool finalRelease;
  {
    std::lock_guard<std::mutex> lock(player->bufferMutex);
    finalRelease =
        player->decodeBatchDepth.fetch_sub(1, std::memory_order_acq_rel) == 1;
  }
  if (finalRelease) {
    player->freeSpace.notify_all();
    player->eofCV.notify_all();
  }
}

void VideoPlayer::destroyVideoTextures() {
  std::lock_guard<std::mutex> lock(videoFrameMutex);
  video::destroyHardwareVideoTextures(hardwareTextures);
  presentingHardwareFrame = false;
  if (bgfx::isValid(videoTextureY)) {
    bgfx::destroy(videoTextureY);
    videoTextureY = BGFX_INVALID_HANDLE;
  }
  if (bgfx::isValid(videoTextureUV)) {
    bgfx::destroy(videoTextureUV);
    videoTextureUV = BGFX_INVALID_HANDLE;
  }
  display = {};
  videoFrameWidth = 0;
  videoFrameHeight = 0;
  hasVideoFrame = false;
  presentedContentIdentity = 0;
}

void VideoPlayer::unloadVideo() {
  stopPredecoding();
  {
    std::lock_guard<std::mutex> frameLock(videoFrameMutex);
    hasVideoFrame = false;
    presentedContentIdentity = 0;
  }
  {
    std::lock_guard<std::mutex> videoLock(videoMutex);
    if (swsContext) {
      sws_freeContext(swsContext);
      swsContext = nullptr;
    }
    if (formatContext) {
      avformat_close_input(&formatContext);
      formatContext = nullptr;
    }
    if (codecContext) {
      avcodec_free_context(&codecContext);
      codecContext = nullptr;
    }
    videoStreamIndex = -1;
    seekPositionMicros = 0;
  }
  destroyVideoTextures();
  hardwareDecoderConfigured = false;
  softwareFallbackRequested = false;
  reservedDecodedBytes = 0;
  {
    std::lock_guard<std::mutex> lock(recycleMutex);
    for (auto *f : recyclePool) {
      av_frame_free(&f);
    }
    recyclePool.clear();
    retainRecycledBuffers = true;
  }
}

bool VideoPlayer::loadVideo(const std::string &videoPath,
                            std::atomic<bool> &isCancelled) {
  return loadVideo(videoPath, isCancelled, LoadLimits{});
}

bool VideoPlayer::loadVideo(const std::string &videoPath,
                            std::atomic<bool> &isCancelled,
                            const LoadLimits &limits) {
  unloadVideo();
  if (isCancelled.load(std::memory_order_relaxed)) {
    return false;
  }
  {
    std::lock_guard<std::mutex> videoLock(videoMutex);
    AVFormatContext *tempFormatContext = avformat_alloc_context();
    if (tempFormatContext == nullptr) {
      return false;
    }
    auto fail = [&]() {
      if (swsContext != nullptr) {
        sws_freeContext(swsContext);
        swsContext = nullptr;
      }
      if (codecContext != nullptr) {
        avcodec_free_context(&codecContext);
      }
      if (formatContext != nullptr) {
        avformat_close_input(&formatContext);
      } else if (tempFormatContext != nullptr) {
        avformat_close_input(&tempFormatContext);
      }
      destroyVideoTextures();
      reservedDecodedBytes = 0;
      videoStreamIndex = -1;
      return false;
    };
    // AVIO retains a copy of this callback. Its opaque pointer must outlive
    // the caller's temporary cancellation flag.
    openingCancellation = &isCancelled;
    tempFormatContext->interrupt_callback = {
        [](void *opaque) -> int {
          const auto *cancel = static_cast<VideoPlayer *>(opaque)->openingCancellation;
          return cancel && cancel->load(std::memory_order_relaxed);
        }, this};
    tempFormatContext->flags |= AVFMT_FLAG_GENPTS | AVFMT_FLAG_SORT_DTS;
    const bool probed = video::openLocalMediaInput(&tempFormatContext, videoPath.c_str()) >= 0 &&
        avformat_find_stream_info(tempFormatContext, nullptr) >= 0;
    openingCancellation = nullptr;
    if (!probed || isCancelled) {
      return fail();
    }

    for (unsigned i = 0; i < tempFormatContext->nb_streams; i++) {
      if (tempFormatContext->streams[i]->codecpar->codec_type ==
          AVMEDIA_TYPE_VIDEO) {
        videoStreamIndex = i;
        break;
      }
    }

    if (videoStreamIndex == -1) {
      return fail();
    }
    auto videoStream = tempFormatContext->streams[videoStreamIndex];
    const auto boundedLayout = [&](int width, int height) {
      const auto layout = video::videoDecodedMemoryLayout(width, height);
      if (!layout || limits.maximumDimension <= 0 || width <= 0 ||
          height <= 0 || width > limits.maximumDimension ||
          height > limits.maximumDimension ||
          layout->rgbaBytes > limits.maximumRgbaBytes ||
          layout->residentBytes > limits.maximumDecodedBytes) {
        return std::optional<video::VideoDecodedMemoryLayout>{};
      }
      return layout;
    };
    if (limits.requirePreallocationBounds &&
        !boundedLayout(videoStream->codecpar->width,
                       videoStream->codecpar->height)) {
      return fail();
    }
    const AVCodec *codec =
        avcodec_find_decoder(videoStream->codecpar->codec_id);
    if (!codec) {
      return fail();
    }
    codecContext = avcodec_alloc_context3(codec);
    if (codecContext == nullptr ||
        avcodec_parameters_to_context(codecContext, videoStream->codecpar) <
            0) {
      return fail();
    }
    if (limits.requirePreallocationBounds &&
        !boundedLayout(codecContext->width, codecContext->height)) {
      return fail();
    }

    // Fix missing extradata (SPS/PPS)
    if (!codecContext->extradata || codecContext->extradata_size <= 0) {
      SDL_Log("Fixing missing SPS/PPS extradata");
      AVCodecParameters *codecParams = videoStream->codecpar;
      if (codecParams->extradata_size > 0 && codecParams->extradata) {
        auto *extraData = static_cast<uint8_t *>(av_mallocz(
            codecParams->extradata_size + AV_INPUT_BUFFER_PADDING_SIZE));
        if (extraData == nullptr) {
          return fail();
        }
        memcpy(extraData, codecParams->extradata, codecParams->extradata_size);
        codecContext->extradata = extraData;
        codecContext->extradata_size = codecParams->extradata_size;
      }
    }
    // Bounded skin movies keep their established CPU allocation contract.
    // Native decoder pools have platform-owned allocations outside that bound.
    if (!limits.requirePreallocationBounds && video::hardwareVideoRenderingAvailable() &&
        bgfx::isValid(fullscreenProgram) && bgfx::isValid(embeddedProgram)) {
      hardwareDecoderConfigured = video::configureHardwareVideoDecoder(codecContext);
    }
    if (avcodec_open2(codecContext, codec, nullptr) < 0) {
      if (!hardwareDecoderConfigured) return fail();
      avcodec_free_context(&codecContext);
      hardwareDecoderConfigured = false;
      codecContext = avcodec_alloc_context3(codec);
      if (!codecContext || avcodec_parameters_to_context(codecContext, videoStream->codecpar) < 0 ||
          avcodec_open2(codecContext, codec, nullptr) < 0) return fail();
    }
    const auto decodedLayout =
        boundedLayout(codecContext->width, codecContext->height);
    if (!decodedLayout) {
      return fail();
    }
    reservedDecodedBytes = decodedLayout->residentBytes;
    startPTS = videoStream->start_time;
    if (startPTS == AV_NOPTS_VALUE) {
      startPTS = 0; // Default to 0 if start_time is not available
    }
    // auto num = videoStream->avg_frame_rate.num;
    // auto den = videoStream->avg_frame_rate.den;
    // if (den == 0) {
    //   SDL_Log("Warning: video stream has zero frame rate");
    // } else {
    //   fps = static_cast<float>(num) / static_cast<float>(den);
    // }

    if (!updateVideoTexture(codecContext->width, codecContext->height)) {
      SDL_Log("Unsupported YUV420 video dimensions: %d x %d",
              codecContext->width, codecContext->height);
      return fail();
    }

    display = displayGeometry(tempFormatContext, videoStream, videoFrameWidth, videoFrameHeight);
    formatContext = tempFormatContext;
    tempFormatContext = nullptr;
    if (isCancelled.load(std::memory_order_relaxed)) {
      return fail();
    }
    isEOF = false;
    predecodingActive = true;
    try {
      predecodeThread = std::thread(&VideoPlayer::predecodeFrames, this);
    } catch (...) {
      predecodingActive = false;
      return fail();
    }
    return true;
  }
}

long long VideoPlayer::getDurationMicros() const {
  std::lock_guard<std::mutex> videoLock(videoMutex);
  if (formatContext == nullptr || videoStreamIndex < 0 ||
      static_cast<unsigned>(videoStreamIndex) >= formatContext->nb_streams) {
    return 0;
  }

  const AVStream *videoStream = formatContext->streams[videoStreamIndex];
  if (videoStream != nullptr && videoStream->duration != AV_NOPTS_VALUE &&
      videoStream->duration > 0) {
    return std::max<long long>(
        0, av_rescale_q(videoStream->duration, videoStream->time_base,
                        AVRational{1, AV_TIME_BASE}));
  }

  if (formatContext->duration != AV_NOPTS_VALUE &&
      formatContext->duration > 0) {
    return static_cast<long long>(formatContext->duration);
  }

  return 0;
}

bool VideoPlayer::hasPendingPresentation() const {
  if (!isPlaying || decodeSuspended || !formatContext || videoStreamIndex < 0) return false;
  if (softwareFallbackRequested) return true;
  std::unique_lock lock(bufferMutex, std::try_to_lock);
  if (!lock.owns_lock()) return true;
  if (bufferSize == 0) return !isEOF;
  // A paused clock cannot make a future frame due. Empty queues still need
  // polling until a worker supplies a frame or confirms EOF for this seek.
  const auto pts = frameBuffer[bufferHead]->pts;
  const auto next = av_rescale_q(pts - startPTS,
      formatContext->streams[videoStreamIndex]->time_base, {1, AV_TIME_BASE});
  return stopwatch->elapsedMicros() - startTime >= next;
}

void VideoPlayer::update() {
  if (!isPlaying)
    return;
  if (decodeSuspended.load(std::memory_order_acquire)) {
    return;
  }
  if (formatContext == nullptr || videoStreamIndex < 0) {
    return;
  }
  if (softwareFallbackRequested.exchange(false, std::memory_order_acq_rel)) {
    if (!restartSoftwareDecoder()) isPlaying = false;
    return;
  }
  if (bufferSize.load(std::memory_order_acquire) == 0) {
    return;
  }

  AVFrame *currentFrame = nullptr;
  double frameTime = 0.0;
  {
    std::lock_guard<std::mutex> lock(bufferMutex);
    const auto elapsedTime = stopwatch->elapsedMicros() - startTime;
    // Select the newest due frame from this bounded queue snapshot. Even when
    // decoding is late, keep one image to present instead of dropping every
    // frame and waiting for the decoder to catch the advancing audio clock.
    while (bufferSize > 0) {
      AVFrame *nextFrame = frameBuffer[bufferHead];
      // Compare in the same integer timebase as the audio clock. Rounding
      // 950 ms in two different double expressions can strand a paused frame.
      const auto nextTime = av_rescale_q(nextFrame->pts - startPTS,
          formatContext->streams[videoStreamIndex]->time_base, {1, AV_TIME_BASE});
      if (elapsedTime < nextTime) break;
      if (currentFrame != nullptr) recycleFrame(currentFrame);
      currentFrame = nextFrame;
      frameTime = static_cast<double>(nextTime) / AV_TIME_BASE;
      frameBuffer[bufferHead] = nullptr;
      bufferHead = (bufferHead + 1) % maxBufferSize;
      --bufferSize;
    }
  }
  if (currentFrame == nullptr) return;
  freeSpace.notify_one();

  if (currentFrame->format == AV_PIX_FMT_VIDEOTOOLBOX) {
    bool imported;
    {
      std::lock_guard<std::mutex> frameLock(videoFrameMutex);
      imported = video::importHardwareVideoFrame(*currentFrame, hardwareTextures);
      if (imported) {
        presentingHardwareFrame = true;
        lastFramePTS = frameTime;
        hasVideoFrame = true;
        presentedContentIdentity = rendering::nextContentIdentity();
      } else {
        presentedContentIdentity = 0;
      }
    }
    recycleFrame(currentFrame);
    if (!imported) softwareFallbackRequested.store(true, std::memory_order_release);
    return;
  }

  std::lock_guard<std::mutex> frameLock(videoFrameMutex);

  // Upload to BGFX textures.
  // Use bgfx::copy + explicit pitch because decoder output can be padded
  // (linesize > plane width), and the frame is recycled right after upload.
  const auto layout = video::makeYuv420FrameLayout(
      videoFrameWidth, videoFrameHeight, currentFrame->linesize[0],
      currentFrame->linesize[1], currentFrame->linesize[2]);
  if (!layout || currentFrame->data[0] == nullptr ||
      currentFrame->data[1] == nullptr || currentFrame->data[2] == nullptr ||
      !bgfx::isValid(videoTextureY) || !bgfx::isValid(videoTextureUV)) {
    presentedContentIdentity = 0;
    SDL_Log("Rejected invalid decoded YUV420 frame layout");
    recycleFrame(currentFrame);
    return;
  }

  bgfx::updateTexture2D(
      videoTextureY, 0, 0, 0, 0, layout->width, layout->height,
      bgfx::copy(currentFrame->data[0], layout->yBytes), layout->yPitch);
  // Interleave directly into bgfx's upload storage. Preserve both decoded
  // chroma samples and row strides without allocating another frame.
  const auto uv = bgfx::alloc(2U * layout->chromaWidth * layout->chromaHeight);
  video::interleaveChroma(uv->data, currentFrame->data[1], currentFrame->data[2],
                          layout->chromaWidth, layout->chromaHeight,
                          layout->uPitch, layout->vPitch);
  bgfx::updateTexture2D(videoTextureUV, 0, 0, 0, 0, layout->chromaWidth,
                        layout->chromaHeight, uv, UINT16_MAX);
  softwareColorRows = video::videoColorRows(
      currentFrame->colorspace, currentFrame->color_range == AVCOL_RANGE_JPEG);

  lastFramePTS = frameTime;
  hasVideoFrame = true;
  presentingHardwareFrame = false;
  presentedContentIdentity = rendering::nextContentIdentity();
  video::destroyHardwareVideoTextures(hardwareTextures);

  // Recycle the displayed frame
  recycleFrame(currentFrame);
}
unsigned int VideoPlayer::getPrecisePosition() {
  // calculate the frame position in microseconds
  return static_cast<unsigned int>(lastFramePTS * 1000000);
}

void VideoPlayer::render(bgfx::ViewId viewId, float viewX, float viewY,
                         float viewWidth, float viewHeight) const {
  (void)renderFullscreen(viewId, viewX, viewY, viewWidth, viewHeight, std::nullopt);
}

bool VideoPlayer::renderComplete(bgfx::ViewId viewId, float viewX, float viewY,
                                 float viewWidth, float viewHeight) const {
  return renderFullscreen(viewId, viewX, viewY, viewWidth, viewHeight, std::nullopt);
}

std::uint64_t VideoPlayer::contentIdentity() const noexcept {
  std::lock_guard<std::mutex> frameLock(videoFrameMutex);
  return hasVideoFrame && isPlaying ? presentedContentIdentity : 0;
}

bool VideoPlayer::renderFullscreenTinted(
    bgfx::ViewId viewId, float viewX, float viewY, float viewWidth,
    float viewHeight, float brightness) const {
  if (!std::isfinite(brightness)) return false;
  return renderFullscreen(viewId, viewX, viewY, viewWidth, viewHeight,
                          std::clamp(brightness, 0.0F, 1.0F));
}

bool VideoPlayer::renderFullscreen(
    bgfx::ViewId viewId, float viewX, float viewY, float viewWidth,
    float viewHeight, std::optional<float> brightness) const {
  std::lock_guard<std::mutex> frameLock(videoFrameMutex);
  if (!hasVideoFrame)
    return false;
  if (!isPlaying) {
    return false;
  }
  const auto program = brightness ? tintedFullscreenProgram : fullscreenProgram;
  const auto y = presentingHardwareFrame ? hardwareTextures.planes[0] : videoTextureY;
  const auto uv = presentingHardwareFrame ? hardwareTextures.planes[1] : videoTextureUV;
  if (!bgfx::isValid(program) || (brightness && !bgfx::isValid(fullscreenTint)) ||
      !std::isfinite(viewWidth) || !std::isfinite(viewHeight) ||
      viewWidth <= 0.0F || viewHeight <= 0.0F ||
      !bgfx::isValid(s_texY) || !bgfx::isValid(s_texU) ||
      !bgfx::isValid(y) || !bgfx::isValid(uv) ||
      !std::all_of(videoColorUniforms.begin(), videoColorUniforms.end(),
                   [](auto handle) { return bgfx::isValid(handle); })) {
    return false;
  }

  if (!bindVideoQuad({viewX, viewY, viewX + viewWidth, viewY + viewHeight}, display)) {
    return false;
  }
  bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                 BGFX_STATE_BLEND_ALPHA);
  bgfx::setTexture(0, s_texY, y);
  bgfx::setTexture(1, s_texU, uv);
  const auto &rows = presentingHardwareFrame ? hardwareTextures.colorRows : softwareColorRows;
  for (size_t row = 0; row < 3; ++row)
    bgfx::setUniform(videoColorUniforms[row], rows[row].data());

  if (brightness) {
    const float tint[4] = {*brightness, *brightness, *brightness, 1.0F};
    bgfx::setUniform(fullscreenTint, tint);
  }
  bgfx::submit(viewId, program);
  return true;
}

void VideoPlayer::renderEmbedded(
    bgfx::ViewId viewId, const video::EmbeddedYuvQuadLayout &quad,
    std::uint64_t state,
    std::optional<rendering::DrawableScissor> scissor) const {
  const auto submission = prepareEmbeddedSubmission(quad, state, scissor);
  if (submission) {
    auto committed = *submission;
    if (bgfx::getAvailTransientVertexBuffer(
            static_cast<std::uint32_t>(committed.quad.vertices.size()),
            embeddedYuvVertexLayout()) >= committed.quad.vertices.size() &&
        bgfx::getAvailTransientIndexBuffer(
            static_cast<std::uint32_t>(committed.quad.indices.size())) >=
            committed.quad.indices.size()) {
      commitPreparedEmbedded(committed);
      submitPreparedEmbedded(viewId, committed);
    }
  }
}

std::optional<VideoPlayer::PreparedEmbeddedSubmission>
VideoPlayer::prepareEmbeddedSubmission(
    const video::EmbeddedYuvQuadLayout &quad, std::uint64_t state,
    std::optional<rendering::DrawableScissor> scissor) const {
  std::lock_guard<std::mutex> frameLock(videoFrameMutex);
  const auto y = presentingHardwareFrame ? hardwareTextures.planes[0] : videoTextureY;
  const auto uv = presentingHardwareFrame ? hardwareTextures.planes[1] : videoTextureUV;
  if (!hasVideoFrame || !isPlaying || !bgfx::isValid(embeddedProgram) ||
      !bgfx::isValid(y) || !bgfx::isValid(uv) ||
      !bgfx::isValid(s_texY) || !bgfx::isValid(s_texU) ||
      !std::all_of(videoColorUniforms.begin(), videoColorUniforms.end(),
                   [](auto handle) { return bgfx::isValid(handle); })) return std::nullopt;
  auto oriented = quad;
  for (auto &vertex : oriented.vertices) display.sourceUv(vertex.u, vertex.v);
  return PreparedEmbeddedSubmission{
      .quad = oriented,
      .state = state,
      .scissor = scissor,
      .program = embeddedProgram,
      .textures = {y, uv},
      .samplers = {s_texY, s_texU},
      .colorRows = presentingHardwareFrame ? hardwareTextures.colorRows : softwareColorRows,
      .nativeSurface = presentingHardwareFrame};
}

void VideoPlayer::commitPreparedEmbedded(
    PreparedEmbeddedSubmission &submission) const noexcept {
  bgfx::allocTransientVertexBuffer(
      &submission.vertexBuffer,
      static_cast<std::uint32_t>(submission.quad.vertices.size()),
      embeddedYuvVertexLayout());
  bgfx::allocTransientIndexBuffer(
      &submission.indexBuffer,
      static_cast<std::uint32_t>(submission.quad.indices.size()));
  auto *vertices =
      reinterpret_cast<EmbeddedYuvVertex *>(submission.vertexBuffer.data);
  for (std::size_t index = 0; index < submission.quad.vertices.size();
       ++index) {
    const auto &source = submission.quad.vertices[index];
    vertices[index] = {.x = source.x,
                       .y = source.y,
                       .z = 0.0F,
                       .u = source.u,
                       .v = source.v,
                       .abgr = packAbgr(source)};
  }
  std::memcpy(submission.indexBuffer.data, submission.quad.indices.data(),
              submission.quad.indices.size() *
                  sizeof(submission.quad.indices.front()));
}

void VideoPlayer::submitPreparedEmbedded(
    bgfx::ViewId viewId,
    const PreparedEmbeddedSubmission &submission) const noexcept {
  bgfx::setState(submission.state);
  if (submission.scissor && submission.scissor->enabled) {
    bgfx::setScissor(static_cast<std::uint16_t>(submission.scissor->x),
                     static_cast<std::uint16_t>(submission.scissor->y),
                     static_cast<std::uint16_t>(submission.scissor->width),
                     static_cast<std::uint16_t>(submission.scissor->height));
  } else {
    bgfx::setScissor();
  }
  bgfx::setVertexBuffer(0, &submission.vertexBuffer);
  bgfx::setIndexBuffer(&submission.indexBuffer);
  constexpr std::uint32_t samplerFlags =
      BGFX_SAMPLER_UVW_CLAMP;
  bgfx::setTexture(0, submission.samplers[0], submission.textures[0],
                   samplerFlags);
  bgfx::setTexture(1, submission.samplers[1], submission.textures[1],
                   samplerFlags);
  for (size_t row = 0; row < 3; ++row)
    bgfx::setUniform(videoColorUniforms[row], submission.colorRows[row].data());
  bgfx::submit(viewId, submission.program);
}

void VideoPlayer::play() {
  if (!isPlaying) {
    // Start playback
    startTime = stopwatch->elapsedMicros();
  } else if (isPaused) {
    // Resume playback
    long long now = stopwatch->elapsedMicros();
    double elapsedTime = (now - startTime) / 1000000.0;
    startTime =
        now - static_cast<long long>((lastFramePTS - elapsedTime) * 1000000);
  }
  isPlaying = true;
  isPaused = false;
  eofCV.notify_all();
}

void VideoPlayer::playFrom(int64_t micro) {
  micro = std::max<int64_t>(0, micro);
  seek(micro);
  startTime = stopwatch->elapsedMicros() - micro;
  lastFramePTS = static_cast<double>(micro) / 1000000.0;
  isPlaying = true;
  isPaused = false;
  eofCV.notify_all();
}

void VideoPlayer::pause() { isPaused = true; }

void VideoPlayer::stop() {
  std::lock_guard<std::mutex> frameLock(videoFrameMutex);
  isPlaying = false;
  hasVideoFrame = false;
  presentedContentIdentity = 0;
}

void VideoPlayer::setDecodeSuspended(bool suspended) {
  {
    // Resume must not notify between the output wait's false predicate and
    // its atomic unlock-and-wait, or an empty queue can remain asleep forever.
    std::lock_guard<std::mutex> lock(bufferMutex);
    if (decodeSuspended.exchange(suspended, std::memory_order_acq_rel) == suspended) {
      return;
    }
  }
  {
    std::lock_guard<std::mutex> frameLock(videoFrameMutex);
    if (presentedContentIdentity != 0)
      presentedContentIdentity = rendering::nextContentIdentity();
  }
  freeSpace.notify_all();
  eofCV.notify_all();
}

void VideoPlayer::handleMemoryPressure(MemoryPressureMode mode) {
  if (mode == MemoryPressureMode::DiscardIdle) {
    setDecodeSuspended(true);
    std::lock_guard<std::mutex> videoLock(videoMutex);
    std::lock_guard<std::mutex> bufferLock(bufferMutex);
    for (AVFrame *&frame : frameBuffer) {
      if (frame != nullptr) {
        av_frame_free(&frame);
      }
    }
    bufferHead = 0;
    bufferTail = 0;
    bufferSize = 0;
  }
  {
    std::lock_guard<std::mutex> recycleLock(recycleMutex);
    for (AVFrame *&frame : recyclePool) {
      av_frame_free(&frame);
    }
    recyclePool.clear();
  }
  freeSpace.notify_all();
}

bool VideoPlayer::updateVideoTexture(int width, int height) {
  const auto layout = video::makeYuv420FrameLayout(width, height);
  if (!layout) {
    return false;
  }
  std::lock_guard<std::mutex> lock(videoFrameMutex);
  if (layout->width != videoFrameWidth || layout->height != videoFrameHeight) {
    if (bgfx::isValid(videoTextureY)) {
      bgfx::destroy(videoTextureY);
      videoTextureY = BGFX_INVALID_HANDLE;
    }
    if (bgfx::isValid(videoTextureUV)) {
      bgfx::destroy(videoTextureUV);
      videoTextureUV = BGFX_INVALID_HANDLE;
    }

    videoFrameWidth = layout->width;
    videoFrameHeight = layout->height;

    // Create textures for Y and interleaved UV planes
    videoTextureY = bgfx::createTexture2D(
        layout->width, layout->height, false, 1,
        bgfx::TextureFormat::R8, BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE);

    videoTextureUV = bgfx::createTexture2D(
        layout->chromaWidth, layout->chromaHeight, false, 1,
        bgfx::TextureFormat::RG8, BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE);
    if (!bgfx::isValid(videoTextureY) || !bgfx::isValid(videoTextureUV)) {
      if (bgfx::isValid(videoTextureY)) {
        bgfx::destroy(videoTextureY);
      }
      if (bgfx::isValid(videoTextureUV)) {
        bgfx::destroy(videoTextureUV);
      }
      videoTextureY = BGFX_INVALID_HANDLE;
      videoTextureUV = BGFX_INVALID_HANDLE;
      videoFrameWidth = 0;
      videoFrameHeight = 0;
      return false;
    }
  }
  return true;
}

void VideoPlayer::seek(int64_t micro) {
  std::lock_guard<std::mutex> videoLock(videoMutex);
  {
    std::lock_guard<std::mutex> frameLock(videoFrameMutex);
    // Retained pixels may remain visible until a replacement arrives, but no
    // output from before the seek may be treated as this playback epoch.
    if (presentedContentIdentity != 0)
      presentedContentIdentity = rendering::nextContentIdentity();
  }
  if (!formatContext || !codecContext || videoStreamIndex < 0)
    return;

  // Convert microseconds to stream time base
  int64_t seekTarget = startPTS +
      av_rescale_q(micro, {1, AV_TIME_BASE},
                   formatContext->streams[videoStreamIndex]->time_base);

  // Perform the seek operation
  if (av_seek_frame(formatContext, videoStreamIndex, seekTarget,
                    AVSEEK_FLAG_BACKWARD) < 0) {
    SDL_Log("Failed to seek to %" PRId64 " microseconds", micro);
    return;
  }
  avcodec_flush_buffers(codecContext);
  seekPositionMicros = micro;

  {
    std::lock_guard<std::mutex> lock(bufferMutex);
    for (size_t i = 0; i < maxBufferSize; ++i) {
      if (frameBuffer[i] != nullptr) {
        recycleFrame(frameBuffer[i]);
        frameBuffer[i] = nullptr;
      }
    }
    bufferHead = bufferTail = 0;
    bufferSize = 0;
  }
  {
    // Pair seek publication with the EOF wait, just as shutdown does.
    std::lock_guard<std::mutex> lock(eofMutex);
    isEOF = false;
    decodeGeneration.fetch_add(1, std::memory_order_release);
  }
  freeSpace.notify_all();

  // Reinitialize timing
  lastFramePTS = 0;
  startTime = stopwatch->elapsedMicros();
  // Keep the uploaded image visible while decoding the replacement. stop()
  // and unloadVideo() still retire it when playback or the clip changes.

  // Notify predecoding thread to continue from the new position
  SDL_Log("Seeked to %" PRId64 " microseconds", micro);
  eofCV.notify_all();
}

void VideoPlayer::predecodeFrames() {
  AVPacket *localPacket = av_packet_alloc();
  AVFrame *decodedFrame = av_frame_alloc();
  AVFrame *seekPrerollFrame = av_frame_alloc();
  if (localPacket == nullptr || decodedFrame == nullptr || seekPrerollFrame == nullptr) {
    av_packet_free(&localPacket);
    av_frame_free(&decodedFrame);
    av_frame_free(&seekPrerollFrame);
    return;
  }

  video::VideoDecodeState decodeState;
  bool pendingDecodedFrame = false;
  bool queuedInitialFrame = false;
  std::uint64_t observedGeneration =
      decodeGeneration.load(std::memory_order_acquire);

  auto queueDecodedFrame = [&]() {
    const auto timestamp = decodedFrame->best_effort_timestamp != AV_NOPTS_VALUE
        ? decodedFrame->best_effort_timestamp : decodedFrame->pts;
    AVFrame *targetFrame = getRecycledFrame();
    if (targetFrame == nullptr) {
      SDL_Log("Failed to allocate a decoded video frame");
      return;
    }
    if (videoFrameWidth <= 0 || videoFrameHeight <= 0) {
      recycleFrame(targetFrame);
      return;
    }

    const bool nativeFrame = decodedFrame->format == AV_PIX_FMT_VIDEOTOOLBOX;
    if (nativeFrame && (decodedFrame->width != videoFrameWidth || decodedFrame->height != videoFrameHeight ||
                       !decodedFrame->data[3])) {
      softwareFallbackRequested.store(true, std::memory_order_release);
      recycleFrame(targetFrame);
      return;
    }
    if (nativeFrame || canReferenceYuvFrame(*decodedFrame, videoFrameWidth, videoFrameHeight)) {
      {
        std::lock_guard<std::mutex> lock(recycleMutex);
        retainRecycledBuffers = false;
        for (auto *frame : recyclePool) av_frame_unref(frame);
      }
      av_frame_unref(targetFrame);
      if (av_frame_ref(targetFrame, decodedFrame) < 0) {
        recycleFrame(targetFrame);
        return;
      }
    } else {
      swsContext = sws_getCachedContext(swsContext, decodedFrame->width,
          decodedFrame->height, static_cast<AVPixelFormat>(decodedFrame->format),
          videoFrameWidth, videoFrameHeight, AV_PIX_FMT_YUV420P,
          SWS_BILINEAR, nullptr, nullptr, nullptr);
      if (!swsContext) {
        recycleFrame(targetFrame);
        return;
      }
      const bool canReuseExistingBuffer =
          targetFrame->buf[0] != nullptr &&
          targetFrame->format == AV_PIX_FMT_YUV420P &&
          targetFrame->width == videoFrameWidth &&
          targetFrame->height == videoFrameHeight;
      if (!canReuseExistingBuffer) {
        av_frame_unref(targetFrame);
        targetFrame->format = AV_PIX_FMT_YUV420P;
        targetFrame->width = videoFrameWidth;
        targetFrame->height = videoFrameHeight;
        if (av_frame_get_buffer(targetFrame, 32) < 0) {
          recycleFrame(targetFrame);
          return;
        }
      }
      if (av_frame_make_writable(targetFrame) < 0) {
        SDL_Log("Failed to make target frame writable");
        recycleFrame(targetFrame);
        return;
      }
      // sws_scale writes pixels, not frame metadata. Explicitly configure
      // both ends even when a recycled context previously carried other tags.
      const auto space = decodedFrame->colorspace;
      const auto matrix = space == AVCOL_SPC_BT709 ? SWS_CS_ITU709
          : space == AVCOL_SPC_BT2020_NCL ? SWS_CS_BT2020 : SWS_CS_ITU601;
      const auto *coefficients = sws_getCoefficients(matrix);
      const auto *description = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(decodedFrame->format));
      const bool rgb = description && (description->flags & AV_PIX_FMT_FLAG_RGB);
      const bool fullRange = !rgb && decodedFrame->color_range == AVCOL_RANGE_JPEG;
      if (sws_setColorspaceDetails(swsContext, coefficients, rgb || fullRange,
                                   coefficients, fullRange, 0, 1 << 16, 1 << 16) < 0) {
        SDL_Log("Could not configure video color conversion");
        recycleFrame(targetFrame);
        return;
      }
      targetFrame->colorspace = space;
      targetFrame->color_range = fullRange ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
      if (sws_scale(swsContext, decodedFrame->data, decodedFrame->linesize, 0,
                    decodedFrame->height, targetFrame->data,
                    targetFrame->linesize) <= 0) {
        SDL_Log("Failed to convert a decoded video frame");
        recycleFrame(targetFrame);
        return;
      }
    }
    targetFrame->pts = timestamp;
    if (!queuedInitialFrame && timestamp != AV_NOPTS_VALUE) {
      // A demuxer can synthesize a positive first timestamp after a zero seek
      // (notably elementary MPEG). With no predecessor, extend that first image
      // back to the target so a frozen export clock can start. Leave every
      // subsequent timestamp unchanged to preserve playback timing.
      // Round down: a fraction of a stream tick in the future can also stall
      // an export whose microsecond clock is held at the seek target.
      const auto seekTimestamp = startPTS + av_rescale_q_rnd(
          seekPositionMicros,
          {1, AV_TIME_BASE}, formatContext->streams[videoStreamIndex]->time_base,
          AV_ROUND_DOWN);
      targetFrame->pts = std::min(timestamp, seekTimestamp);
    }
    std::lock_guard<std::mutex> lock(bufferMutex);
    if (predecodingActive && bufferSize < maxBufferSize) {
      frameBuffer[bufferTail] = targetFrame;
      bufferTail = (bufferTail + 1) % maxBufferSize;
      ++bufferSize;
      queuedInitialFrame = true;
    } else {
      recycleFrame(targetFrame);
    }
  };

  while (predecodingActive.load(std::memory_order_acquire)) {
    const std::uint64_t generation =
        decodeGeneration.load(std::memory_order_acquire);
    if (generation != observedGeneration) {
      av_packet_unref(localPacket);
      decodeState.reset();
      av_frame_unref(seekPrerollFrame);
      av_frame_unref(decodedFrame);
      pendingDecodedFrame = false;
      queuedInitialFrame = false;
      observedGeneration = generation;
      isEOF = false;
    }

    {
      std::unique_lock<std::mutex> lock(bufferMutex);
      freeSpace.wait(lock, [this] {
        const bool canDecode = !decodeSuspended.load(std::memory_order_acquire) &&
                               decodeBatchDepth.load(std::memory_order_acquire) == 0;
        return !predecodingActive.load(std::memory_order_acquire) ||
               (canDecode && bufferSize < maxBufferSize);
      });
    }

    if (!predecodingActive.load(std::memory_order_acquire)) {
      decodeState.cancel();
      break;
    }
    if (decodeSuspended.load(std::memory_order_acquire)) {
      continue;
    }

    const auto action = decodeState.nextAction(
        bufferSize.load(std::memory_order_acquire) < maxBufferSize);
    if (action == video::VideoDecodeAction::WaitForOutput) {
      continue;
    }
    if (action == video::VideoDecodeAction::Finished) {
      std::unique_lock<std::mutex> lock(eofMutex);
      if (decodeGeneration.load(std::memory_order_acquire) != observedGeneration) continue;
      isEOF = true;
      eofCV.wait(lock, [this, observedGeneration] {
        return !predecodingActive.load(std::memory_order_acquire) ||
               decodeGeneration.load(std::memory_order_acquire) !=
                   observedGeneration;
      });
      continue;
    }

    {
      std::lock_guard<std::mutex> videoLock(videoMutex);
      const bool canDecode = !decodeSuspended.load(std::memory_order_acquire) &&
                             decodeBatchDepth.load(std::memory_order_acquire) == 0;
      if (!canDecode) {
        continue;
      }
      if (!formatContext || !codecContext) {
        decodeState.onReceive(video::VideoReceiveResult::Error);
        continue;
      }
      if (decodeGeneration.load(std::memory_order_acquire) !=
          observedGeneration) {
        continue;
      }

      if (pendingDecodedFrame) {
        // The preceding image used one queue slot. Respect the bounded output
        // wait before admitting the future frame; never receive over it.
        queueDecodedFrame();
        pendingDecodedFrame = false;
        continue;
      }

      if (action == video::VideoDecodeAction::ReceiveFrame) {
        av_frame_unref(decodedFrame);
        const int result = avcodec_receive_frame(codecContext, decodedFrame);
        if (result == 0) {
          decodeState.onReceive(video::VideoReceiveResult::Frame);
          const auto timestamp = decodedFrame->best_effort_timestamp != AV_NOPTS_VALUE
              ? decodedFrame->best_effort_timestamp : decodedFrame->pts;
          const auto frameTime = timestamp == AV_NOPTS_VALUE ? seekPositionMicros
              : av_rescale_q(timestamp - startPTS,
                             formatContext->streams[videoStreamIndex]->time_base, {1, AV_TIME_BASE});
          if (frameTime < seekPositionMicros) {
            // Retain only the latest predecessor, without converting or filling
            // the output queue. Sparse/VFR intervals can be much longer than
            // 100 ms, and a frozen export clock cannot wait for a future image.
            av_frame_unref(seekPrerollFrame);
            av_frame_move_ref(seekPrerollFrame, decodedFrame);
          } else if (frameTime > seekPositionMicros && seekPrerollFrame->format != AV_PIX_FMT_NONE) {
            std::swap(decodedFrame, seekPrerollFrame);
            queueDecodedFrame();
            av_frame_unref(decodedFrame);
            std::swap(decodedFrame, seekPrerollFrame);
            pendingDecodedFrame = true;
          } else {
            av_frame_unref(seekPrerollFrame);
            queueDecodedFrame();
          }
        } else if (result == AVERROR(EAGAIN)) {
          decodeState.onReceive(video::VideoReceiveResult::NeedInput);
        } else if (result == AVERROR_EOF) {
          // A seek into the last frame's interval still needs that image.
          if (seekPrerollFrame->format != AV_PIX_FMT_NONE) {
            std::swap(decodedFrame, seekPrerollFrame);
            queueDecodedFrame();
            av_frame_unref(decodedFrame);
            std::swap(decodedFrame, seekPrerollFrame);
          }
          decodeState.onReceive(video::VideoReceiveResult::EndOfStream);
        } else {
          SDL_Log("Video decoder receive failed: %d", result);
          if (hardwareDecoderConfigured) softwareFallbackRequested.store(true, std::memory_order_release);
          decodeState.onReceive(video::VideoReceiveResult::Error);
        }
      } else if (action == video::VideoDecodeAction::ReadPacket) {
        av_packet_unref(localPacket);
        const int result = av_read_frame(formatContext, localPacket);
        if (result >= 0) {
          if (localPacket->stream_index == videoStreamIndex) {
            decodeState.onDemux(video::VideoDemuxResult::VideoPacket);
          } else {
            av_packet_unref(localPacket);
            decodeState.onDemux(video::VideoDemuxResult::SkippedPacket);
          }
        } else if (result == AVERROR_EOF) {
          decodeState.onDemux(video::VideoDemuxResult::EndOfStream);
        } else {
          SDL_Log("Video demux failed before EOF: %d", result);
          decodeState.onDemux(video::VideoDemuxResult::Error);
        }
      } else if (action == video::VideoDecodeAction::SendPacket) {
        const int result = avcodec_send_packet(codecContext, localPacket);
        if (result == 0) {
          av_packet_unref(localPacket);
          decodeState.onPacketSend(video::VideoSendResult::Accepted);
        } else if (result == AVERROR(EAGAIN)) {
          decodeState.onPacketSend(video::VideoSendResult::NeedDrain);
        } else if (result == AVERROR_EOF) {
          av_packet_unref(localPacket);
          decodeState.onPacketSend(video::VideoSendResult::EndOfStream);
        } else {
          SDL_Log("Video decoder rejected a packet: %d", result);
          if (hardwareDecoderConfigured) softwareFallbackRequested.store(true, std::memory_order_release);
          av_packet_unref(localPacket);
          decodeState.onPacketSend(video::VideoSendResult::Error);
        }
      } else if (action == video::VideoDecodeAction::SendFlush) {
        const int result = avcodec_send_packet(codecContext, nullptr);
        if (result == 0) {
          decodeState.onFlushSend(video::VideoSendResult::Accepted);
        } else if (result == AVERROR(EAGAIN)) {
          decodeState.onFlushSend(video::VideoSendResult::NeedDrain);
        } else if (result == AVERROR_EOF) {
          decodeState.onFlushSend(video::VideoSendResult::EndOfStream);
        } else {
          SDL_Log("Video decoder flush failed: %d", result);
          if (hardwareDecoderConfigured) softwareFallbackRequested.store(true, std::memory_order_release);
          decodeState.onFlushSend(video::VideoSendResult::Error);
        }
      }
    }
  }

  av_packet_unref(localPacket);
  av_frame_free(&decodedFrame);
  av_frame_free(&seekPrerollFrame);
  av_packet_free(&localPacket);
}

bool VideoPlayer::restartSoftwareDecoder() {
  // Stop both producer and queue before replacing the context. Keep the last
  // presented surface alive while software decoding seeks to the same clock.
  stopPredecoding();
  {
    std::lock_guard<std::mutex> frameLock(videoFrameMutex);
    if (presentedContentIdentity != 0)
      presentedContentIdentity = rendering::nextContentIdentity();
  }
  const auto position = std::max<int64_t>(0, stopwatch->elapsedMicros() - startTime);
  std::lock_guard<std::mutex> videoLock(videoMutex);
  if (!formatContext || videoStreamIndex < 0) return false;
  const auto *stream = formatContext->streams[videoStreamIndex];
  const auto *codec = avcodec_find_decoder(stream->codecpar->codec_id);
  AVCodecContext *replacement = codec ? avcodec_alloc_context3(codec) : nullptr;
  if (!replacement || avcodec_parameters_to_context(replacement, stream->codecpar) < 0 ||
      avcodec_open2(replacement, codec, nullptr) < 0) {
    avcodec_free_context(&replacement);
    SDL_Log("Cannot reopen video with software decoding");
    return false;
  }
  const auto target = startPTS + av_rescale_q(position, {1, AV_TIME_BASE}, stream->time_base);
  if (av_seek_frame(formatContext, videoStreamIndex, target, AVSEEK_FLAG_BACKWARD) < 0) {
    avcodec_free_context(&replacement);
    SDL_Log("Cannot seek video for software decoding fallback");
    return false;
  }
  avcodec_free_context(&codecContext);
  codecContext = replacement;
  hardwareDecoderConfigured = false;
  softwareFallbackRequested = false;
  seekPositionMicros = position;
  decodeGeneration.fetch_add(1, std::memory_order_release);
  isEOF = false;
  predecodingActive = true;
  try {
    predecodeThread = std::thread(&VideoPlayer::predecodeFrames, this);
  } catch (...) {
    predecodingActive = false;
    return false;
  }
  SDL_Log("Video playback switched to software decoding at %" PRId64 " us", position);
  return true;
}

void VideoPlayer::stopPredecoding() {
  {
    // Publish stop under both wait mutexes so neither decoder wait can miss
    // the notification between checking its predicate and going to sleep.
    std::scoped_lock lock(bufferMutex, eofMutex);
    predecodingActive = false;
  }

  freeSpace.notify_all();
  eofCV.notify_all();
  if (predecodeThread.joinable()) {
    predecodeThread.join();
  }

  // Clear the buffer
  {
    std::lock_guard<std::mutex> lock(bufferMutex);
    for (size_t i = 0; i < maxBufferSize; ++i) {
      if (frameBuffer[i] != nullptr) {
        // Free frames from buffer using recycled pool or direct free
        recycleFrame(frameBuffer[i]);
        frameBuffer[i] = nullptr;
      }
    }
    bufferHead = bufferTail = 0; // Reset buffer indices
    bufferSize = 0;
  }
}

AVFrame *VideoPlayer::getRecycledFrame() {
  std::lock_guard<std::mutex> lock(recycleMutex);
  if (recyclePool.empty()) {
    return av_frame_alloc();
  }
  AVFrame *frame = recyclePool.back();
  recyclePool.pop_back();
  return frame;
}

void VideoPlayer::recycleFrame(AVFrame *frame) {
  if (!frame)
    return;
  std::lock_guard<std::mutex> lock(recycleMutex);
  if (!retainRecycledBuffers) av_frame_unref(frame);
  if (recyclePool.size() >= maxRecyclePoolSize) {
    av_frame_free(&frame);
    return;
  }
  recyclePool.push_back(frame);
}
