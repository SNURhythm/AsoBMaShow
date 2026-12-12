#include <SDL3/SDL.h>
#include "bx/allocator.h"
#include "bx/file.h"

#include "common.h"
#include "ShaderManager.h"
#include "UniformCache.h"
#include <cstdint>
#include <limits>

namespace rendering {
float near_clip = 0.1f;
float far_clip = 100.0f;
bool createRect(bgfx::TransientVertexBuffer &tvb,
                bgfx::TransientIndexBuffer &tib, int x, int y, int width,
                int height, uint32_t color) {
  const float right = static_cast<float>(std::int64_t{x} + width);
  const float bottom = static_cast<float>(std::int64_t{y} + height);
  const PosColorVertex vertices[] = {
      {float(x), float(y), 0.0f, color},
      {right, float(y), 0.0f, color},
      {right, bottom, 0.0f, color},
      {float(x), bottom, 0.0f, color},
  };

  const uint16_t indices[] = {0, 1, 2, 0, 2, 3};

  if (!allocateTransientQuad(tvb, tib, PosColorVertex::ms_decl)) return false;

  bx::memCopy(tvb.data, vertices, sizeof(vertices));
  bx::memCopy(tib.data, indices, sizeof(indices));
  return true;
}

bgfx::TextureHandle sdlSurfaceToBgfxTexture(SDL_Surface *surface) {
  if (surface == nullptr || surface->pixels == nullptr || surface->w <= 0 ||
      surface->h <= 0 || surface->format != SDL_PIXELFORMAT_BGRA32 ||
      surface->w > std::numeric_limits<uint16_t>::max() ||
      surface->h > std::numeric_limits<uint16_t>::max()) {
    SDL_Log("Invalid SDL surface for bgfx texture");
    return BGFX_INVALID_HANDLE;
  }

  const auto rowBytes = static_cast<size_t>(surface->w) * sizeof(Uint32);
  const auto height = static_cast<size_t>(surface->h);
  const auto pitch = static_cast<size_t>(surface->pitch);
  if (surface->pitch <= 0 || pitch < rowBytes ||
      pitch > std::numeric_limits<size_t>::max() / height ||
      rowBytes > std::numeric_limits<uint32_t>::max() / height) {
    SDL_Log("Invalid SDL surface pitch or size for bgfx texture");
    return BGFX_INVALID_HANDLE;
  }
  const auto totalSize = rowBytes * height;
  const bgfx::Memory *mem = bgfx::alloc(static_cast<uint32_t>(totalSize));
  if (mem == nullptr) {
    SDL_Log("Failed to allocate bgfx texture memory");
    return BGFX_INVALID_HANDLE;
  }

  const auto *src = static_cast<const uint8_t *>(surface->pixels);
  if (pitch == rowBytes) {
    bx::memCopy(mem->data, src, totalSize);
  } else {
    for (size_t i = 0; i < height; ++i) {
      bx::memCopy(mem->data + i * rowBytes, src + i * pitch, rowBytes);
    }
  }

  return bgfx::createTexture2D(static_cast<uint16_t>(surface->w),
                               static_cast<uint16_t>(surface->h), false, 1,
                               bgfx::TextureFormat::BGRA8, 0, mem);
}

bool renderFullscreenTexture(bgfx::TextureHandle texture, bgfx::ViewId viewId) {
  return renderTextureRegion(texture, viewId, 0.0f, 0.0f,
                             static_cast<float>(window_width),
                             static_cast<float>(window_height));
}

bool renderFullscreenTextureTint(bgfx::TextureHandle texture,
                                 bgfx::ViewId viewId, float brightness) {
  return renderTextureRegionTint(
      texture, viewId, 0.0f, 0.0f, static_cast<float>(rendering::window_width),
      static_cast<float>(rendering::window_height), brightness);
}

namespace {
bool bindTextureRegion(bgfx::TextureHandle texture, float x, float y,
                       float width, float height) {
  if (!bgfx::isValid(texture) || window_width <= 0 || window_height <= 0 ||
      width <= 0.0f || height <= 0.0f) {
    return false;
  }
  const float right = x + width;
  const float bottom = y + height;
  const float invW = 1.0f / static_cast<float>(window_width);
  const float invH = 1.0f / static_cast<float>(window_height);
  if (!bindTexturedQuad({x, y, right, bottom},
                        {x * invW, y * invH, right * invW, bottom * invH})) {
    return false;
  }

  const auto s_texColor = UniformCache::getInstance().getSampler("s_texColor");
  bgfx::setTexture(0, s_texColor, texture);
  bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                 BGFX_STATE_BLEND_ALPHA);
  return true;
}
} // namespace

bool renderTextureRegion(bgfx::TextureHandle texture, bgfx::ViewId viewId,
                         float x, float y, float width, float height) {
  if (!bindTextureRegion(texture, x, y, width, height)) return false;
  static const bgfx::ProgramHandle kProgram =
      rendering::ShaderManager::getInstance().getProgram(SHADER_TEXT);
  bgfx::submit(viewId, kProgram);
  return true;
}

bool renderTextureRegionTint(bgfx::TextureHandle texture, bgfx::ViewId viewId,
                             float x, float y, float width, float height,
                             float brightness) {
  if (!std::isfinite(brightness) ||
      !bindTextureRegion(texture, x, y, width, height)) {
    return false;
  }
  const float clampedBrightness = std::clamp(brightness, 0.0f, 1.0f);
  const float tintColor[4] = {clampedBrightness, clampedBrightness,
                              clampedBrightness, 1.0f};
  const bgfx::UniformHandle u_tintColor =
      rendering::UniformCache::getInstance().getVec4("u_tintColor");
  bgfx::setUniform(u_tintColor, tintColor);
  static const bgfx::ProgramHandle kProgram =
      rendering::ShaderManager::getInstance().getProgram("vs_text.bin",
                                                         "fs_rect_tint.bin");
  bgfx::submit(viewId, kProgram);
  return true;
}

bool renderTextureRegionScissor(bgfx::TextureHandle texture,
                                bgfx::ViewId viewId, int x, int y, int width,
                                int height) {
  if (width <= 0 || height <= 0) {
    return false;
  }
  rendering::setScissorUI(x, y, width, height);
  const bool complete = renderFullscreenTexture(texture, viewId);
  bgfx::setScissor();
  return complete;
}
} // namespace rendering
