//
// Created by XF on 9/2/2024.
//

#include "SpriteObject.h"
#include "bgfx/bgfx.h"
#include "../rendering/common.h"
#include "../rendering/FrameSubmission.h"
#include "../rendering/ShaderManager.h"

void SpriteObject::renderImpl(RenderContext &context) {
  if (!bgfx::isValid(texture) || !bgfx::isValid(s_texColor) ||
      !rendering::bindTexturedQuad({0.0f, 0.0f, width, height},
                                   {0.0f, tileV, tileU, 0.0f})) {
    rendering::rejectFrameSubmission();
    return;
  }

  bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A |
                 BGFX_STATE_BLEND_ALPHA);
  bgfx::setTexture(0, s_texColor, texture);

  static const bgfx::ProgramHandle kProgram =
      rendering::ShaderManager::getInstance().getProgram(SHADER_TEXT);
  bgfx::submit(rendering::main_view, kProgram);
}
void SpriteObject::setTexture(bgfx::TextureHandle texture) {
  if (bgfx::isValid(this->texture) && this->texture.idx != texture.idx) {
    bgfx::destroy(this->texture);
  }
  this->texture = texture;
}
void SpriteObject::update(float dt) {}
