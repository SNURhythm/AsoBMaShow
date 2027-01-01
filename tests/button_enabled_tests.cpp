#include "../src/view/View.h"
#include "../src/view/ScrollView.h"
#include "../src/view/RecyclerView.h"
#include "../src/view/OverlayPortal.h"
#include "../src/view/BlockingOverlayView.h"
#include "../src/view/FocusNavigation.h"
#include "../src/view/KeybombPreviewView.h"
#include "../src/view/SnappedSlider.h"
#include "../src/ui/PresentationSchedule.h"
#include <functional>
#include <memory>
#include <string>
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wkeyword-macro"
#endif
#define private public
#include "../src/view/Button.h"
#undef private
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <cstdlib>
#include <iostream>
#include <vector>
#include "../src/rendering/UniformCache.h"
#include <bx/math.h>

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0f;
float heightScale = 1.0f;
float ui_scale_x = 1.0f;
float ui_scale_y = 1.0f;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
} // namespace rendering

namespace {
#define REQUIRE(condition) require((condition), #condition, __LINE__)

void require(bool condition, const char *expression, int line) {
  if (condition) {
    return;
  }
  std::cerr << "requirement failed at line " << line << ": " << expression
            << '\n';
  std::exit(1);
}

SDL_Event mouseEvent(SDL_EventType type, int x, int y) {
  SDL_Event event{};
  event.type = type;
  event.button.type = type;
  event.button.button = SDL_BUTTON_LEFT;
  event.button.which = 1;
  event.button.x = x;
  event.button.y = y;
  return event;
}

SDL_Event mouseSynthesizedFingerEvent(SDL_EventType type, float x, float y) {
  SDL_Event event{};
  event.type = type;
  event.tfinger.type = type;
  event.tfinger.touchID = SDL_MOUSE_TOUCHID;
  event.tfinger.fingerID = 0;
  event.tfinger.x = x;
  event.tfinger.y = y;
  return event;
}

SDL_Event mouseMotion(Uint32 which, int x, int y) {
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_MOTION;
  event.motion.which = which;
  event.motion.x = x;
  event.motion.y = y;
  return event;
}

SDL_Event fingerEvent(Uint32 type, int x, int y) {
  SDL_Event event{};
  event.type = type;
  event.tfinger.touchID = 1;
  event.tfinger.fingerID = 7;
  event.tfinger.x = static_cast<float>(x) / rendering::window_width;
  event.tfinger.y = static_cast<float>(y) / rendering::window_height;
  return event;
}

struct CapturedSubmission {
  std::vector<rendering::PosColorVertex> colors;
  rendering::UiBatchState state;
  bool textured = false;
};

class RecordingBackend final : public rendering::UiBatchBackend {
public:
  bool submit(const rendering::UiBatchSubmission &submission) noexcept override {
    submissions.push_back({
        .colors = {submission.colorVertices.begin(),
                   submission.colorVertices.end()},
        .state = submission.state,
        .textured = submission.format ==
                    rendering::UiBatchVertexFormat::Textured});
    return true;
  }
  std::vector<CapturedSubmission> submissions;
};

class MixedContentView final : public View {
public:
  explicit MixedContentView(bgfx::TextureHandle texture = {5},
                            bgfx::UniformHandle sampler = {6},
                            bool imageFade = false)
      : texture(texture), sampler(sampler), imageFade(imageFade) {}

private:
  void renderImpl(RenderContext &context) override {
    const std::array colors = {
        rendering::PosColorVertex{0, 0, 0, 0xc01e140aU},
        rendering::PosColorVertex{20, 0, 0, 0xc01e140aU},
        rendering::PosColorVertex{20, 20, 0, 0xc01e140aU},
        rendering::PosColorVertex{0, 20, 0, 0xc01e140aU}};
    constexpr std::array<std::uint16_t, 6> indices = {0, 1, 2, 0, 2, 3};
    context.appendUiColor(
        colors, indices,
        context.makeUiBatchState(
            rendering::ShaderManager::getInstance().getProgram(SHADER_SIMPLE),
            BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA));
    const std::array texturedVertices = {
        rendering::PosTexCoord0Vertex{20, 0, 0, 0, 0},
        rendering::PosTexCoord0Vertex{40, 0, 0, 1, 0},
        rendering::PosTexCoord0Vertex{40, 20, 0, 1, 1},
        rendering::PosTexCoord0Vertex{20, 20, 0, 0, 1}};
    auto state = context.makeUiBatchState(
        rendering::ShaderManager::getInstance().getProgram(SHADER_TEXT),
        BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA);
    state.texture = texture;
    state.sampler = sampler;
    state.samplerFlags = BGFX_SAMPLER_POINT | BGFX_SAMPLER_U_CLAMP |
                         BGFX_SAMPLER_V_CLAMP;
    if (imageFade) {
      state.program = rendering::ShaderManager::getInstance().getProgram(
          "vs_text.bin", "fs_image_fade.bin");
      state.uniforms[0] = {
          .handle = rendering::UniformCache::getInstance().getVec4(
              "u_imageFadeParams"),
          .value = {1.0F, 0.0F, 0.0F, 0.5F}};
      state.uniforms[1] = {
          .handle = rendering::UniformCache::getInstance().getVec4(
              "u_imageScrimColor"),
          .value = {0.0F, 0.0F, 0.0F, 0.0F}};
      state.uniformCount = 2;
    }
    context.appendUiTextured(texturedVertices, indices, state);
  }
  bgfx::TextureHandle texture;
  bgfx::UniformHandle sampler;
  bool imageFade;
};

void testDisabledButtonDimsWholeContentAndRestoresFollowingViews() {
  RecordingBackend backend;
  rendering::UiBatchRenderer renderer(backend);
  RenderContext context(renderer);
  Button button(0, 0, 100, 50);
  button.setBackgroundColors(Color(40, 50, 60, 200),
                             Color(80, 90, 100, 255),
                             Color(120, 130, 140, 255));
  button.setBorderColors(Color(70, 80, 90, 255), Color(1, 2, 3, 255),
                         Color(4, 5, 6, 255));
  button.setStyledBorderWidth(2);
  button.setContentView(new MixedContentView());
  MixedContentView sibling;
  sibling.setSize(100, 50);
  auto hover = mouseMotion(1, 10, 10);
  button.handleEvents(hover);
  auto down = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
  button.handleEvents(down);
  button.setEnabled(false);
  {
    RenderContext::UiBatchScope batch(context);
    button.render(context);
    sibling.render(context);
  }

  REQUIRE(backend.submissions.size() == 5);
  const auto &decoration = backend.submissions[0].colors;
  REQUIRE(decoration.size() == 20);
  // Each border quad stays outside the interior so translucent fills reveal
  // the scene instead of compositing over an opaque border underlay.
  for (size_t index = 0; index < 16; index += 4) {
    const auto &first = decoration[index];
    const auto &last = decoration[index + 2];
    REQUIRE(last.x <= 2 || first.x >= 98 || last.y <= 2 || first.y >= 48);
  }
  REQUIRE(decoration[0].abgr == 0x725a5046U);
  REQUIRE(decoration[16].abgr == 0x5a3c3228U);
  REQUIRE(backend.submissions[1].colors[0].abgr == 0x561e140aU);
  const auto &disabledTexture = backend.submissions[2];
  REQUIRE(disabledTexture.textured);
  REQUIRE(disabledTexture.state.uniformCount == 1);
  REQUIRE(disabledTexture.state.textureOpacity == 0.45F);
  REQUIRE(disabledTexture.state.uniforms[0].value ==
          (std::array<float, 4>{0.0F, 0.0F, 0.0F, 0.0F}));
  REQUIRE(disabledTexture.state.program.idx !=
          backend.submissions[4].state.program.idx);
  REQUIRE(backend.submissions[3].colors[0].abgr == 0xc01e140aU);
  REQUIRE(backend.submissions[4].state.uniformCount == 0);

  backend.submissions.clear();
  button.setEnabled(true);
  {
    RenderContext::UiBatchScope batch(context);
    button.render(context);
  }
  REQUIRE(backend.submissions.size() == 3);
  REQUIRE(backend.submissions[0].colors[0].abgr == 0xff5a5046U);
  REQUIRE(backend.submissions[0].colors[16].abgr == 0xc83c3228U);
  REQUIRE(backend.submissions[1].colors[0].abgr == 0xc01e140aU);
  REQUIRE(backend.submissions[2].state.uniformCount == 0);

  backend.submissions.clear();
  button.setCornerRadius(8);
  {
    RenderContext::UiBatchScope batch(context);
    button.render(context);
  }
  const auto &rounded = backend.submissions[0].colors;
  REQUIRE(rounded.size() == 42);
  REQUIRE(rounded[0].x == 50 && rounded[0].y == 25);
  REQUIRE(rounded[0].abgr == 0xff5a5046U);
  REQUIRE(rounded[21].abgr == 0xc83c3228U);
}

void testDisabledButtonContentPixels() {
  const auto output = bgfx::createTexture2D(
      64, 64, false, 1, bgfx::TextureFormat::BGRA8, BGFX_TEXTURE_RT);
  const auto readback = bgfx::createTexture2D(
      64, 64, false, 1, bgfx::TextureFormat::BGRA8,
      BGFX_TEXTURE_BLIT_DST | BGFX_TEXTURE_READ_BACK);
  const auto framebuffer = bgfx::createFrameBuffer(1, &output, false);
  // Transparent white and half-alpha white expose alpha loss or an opaque
  // rectangle around disabled image/text content.
  const std::array<std::uint32_t, 2> texels = {0x00ffffffU, 0x80ffffffU};
  const auto texture = bgfx::createTexture2D(
      2, 1, false, 1, bgfx::TextureFormat::RGBA8, 0,
      bgfx::copy(texels.data(), sizeof(texels)));
  REQUIRE(bgfx::isValid(output));
  REQUIRE(bgfx::isValid(readback));
  REQUIRE(bgfx::isValid(framebuffer));
  REQUIRE(bgfx::isValid(texture));
  float ortho[16];
  bx::mtxOrtho(ortho, 0, 64, 64, 0, 0, 100, 0,
               bgfx::getCaps()->homogeneousDepth);
  bgfx::setViewFrameBuffer(rendering::ui_view, framebuffer);
  bgfx::setViewRect(rendering::ui_view, 0, 0, 64, 64);
  bgfx::setViewTransform(rendering::ui_view, nullptr, ortho);
  bgfx::setViewMode(rendering::ui_view, bgfx::ViewMode::Sequential);
  bgfx::setViewClear(rendering::ui_view, BGFX_CLEAR_COLOR, 0x000000ffU);
  const auto sampler =
      rendering::UniformCache::getInstance().getSampler("s_texColor");
  {
    rendering::UiBatchRenderer renderer;
    RenderContext context(renderer);
    Button button(0, 0, 50, 30);
    for (const bool imageFade : {false, true}) {
      button.setContentView(new MixedContentView(texture, sampler, imageFade));
      for (const bool enabled : {false, true, false, true}) {
        button.setEnabled(enabled);
        renderer.beginFrame();
        {
          RenderContext::UiBatchScope batch(context);
          button.render(context);
        }
        bgfx::touch(rendering::ui_view);
        bgfx::blit(rendering::readback_view, readback, 0, 0, output);
        auto frame = bgfx::frame();
        std::vector<std::uint8_t> pixels(64 * 64 * 4);
        const auto readyFrame = bgfx::readTexture(readback, pixels.data());
        REQUIRE(readyFrame != std::numeric_limits<std::uint32_t>::max());
        for (int guard = 0; frame < readyFrame && guard < 16; ++guard) {
          frame = bgfx::frame();
        }
        REQUIRE(frame >= readyFrame);
        const auto channel = [&](int x, int channel) {
          return static_cast<int>(pixels[(10 * 64 + x) * 4 + channel]);
        };
        REQUIRE(std::abs(channel(10, 0) - (enabled ? 23 : 10)) <= 1);
        REQUIRE(std::abs(channel(10, 1) - (enabled ? 15 : 7)) <= 1);
        REQUIRE(std::abs(channel(10, 2) - (enabled ? 8 : 3)) <= 1);
        for (int rgb = 0; rgb < 3; ++rgb) {
          REQUIRE(channel(25, rgb) == 0);
          // At x=35 the pixel center has UV progress 15.5/20=.775;
          // strength .5 gives .8875 alpha, then disabled opacity .45.
          const int expected = imageFade ? (enabled ? 114 : 51)
                                         : (enabled ? 128 : 58);
          REQUIRE(std::abs(channel(35, rgb) - expected) <= 1);
        }
      }
    }
  }
  bgfx::setViewFrameBuffer(rendering::ui_view, BGFX_INVALID_HANDLE);
  bgfx::destroy(framebuffer);
  bgfx::destroy(output);
  bgfx::destroy(readback);
  bgfx::destroy(texture);
}

void testTouchReleaseClearsHoverBeforeClick() {
  for (const bool releaseInside : {true, false}) {
    Button button(0, 0, 100, 50);
    int clicks = 0;
    button.setOnClickListener([&]() {
      REQUIRE(!button.isHovered);
      REQUIRE(button.activeTouchId == -1);
      ++clicks;
    });
    auto mouse = mouseMotion(1, 10, 10);
    button.handleEvents(mouse);
    REQUIRE(button.isHovered);
    auto down = fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10);
    REQUIRE(!button.handleEvents(down));
    auto syntheticMotion = mouseMotion(SDL_TOUCH_MOUSEID, 10, 10);
    button.handleEvents(syntheticMotion);
    auto up = fingerEvent(SDL_EVENT_FINGER_UP, releaseInside ? 10 : 150, 10);
    REQUIRE(!button.handleEvents(up));
    REQUIRE(!button.isHovered);
    REQUIRE(button.activeTouchId == -1);
    REQUIRE(clicks == (releaseInside ? 1 : 0));

    // SDL may deliver its touch-generated mouse motion after finger-up.
    button.handleEvents(syntheticMotion);
    REQUIRE(!button.isHovered);
    button.handleEvents(mouse);
    REQUIRE(button.isHovered);
    auto mouseLeave = mouseMotion(1, 150, 10);
    button.handleEvents(mouseLeave);
    REQUIRE(!button.isHovered);
  }
}

void click(Button &button) {
  auto down = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
  auto up = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
  button.handleEvents(down);
  button.handleEvents(up);
}

void testDisabledButtonBlocksUnderlyingPointerActions() {
  View stack(0, 0, 200, 100);
  int underlyingClicks = 0;
  int disabledClicks = 0;
  auto *underlying = new Button(0, 0, 200, 100);
  underlying->setOnClickListener([&]() { ++underlyingClicks; });
  stack.addView(underlying);
  auto *disabled = new Button(0, 0, 100, 50);
  disabled->setPosition(0, 0, YGPositionTypeAbsolute);
  disabled->setOnClickListener([&]() { ++disabledClicks; });
  disabled->setEnabled(false);
  stack.addView(disabled);

  for (auto event : {mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10),
                     mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10),
                     fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10),
                     fingerEvent(SDL_EVENT_FINGER_UP, 10, 10)}) {
    REQUIRE(!stack.handleEvents(event));
  }
  REQUIRE(underlyingClicks == 0);
  REQUIRE(disabledClicks == 0);
  for (auto event : {mouseMotion(1, 10, 10),
                     fingerEvent(SDL_EVENT_FINGER_MOTION, 10, 10)}) {
    REQUIRE(disabled->handleEvents(event));
    stack.handleEvents(event);
  }
  REQUIRE(underlying->isHovered);
  REQUIRE(!disabled->isHovered);
  REQUIRE(!disabled->mousePressedInside);
  REQUIRE(disabled->activeTouchId == -1);

  auto outsideDown = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 150, 10);
  auto outsideUp = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 150, 10);
  stack.handleEvents(outsideDown);
  stack.handleEvents(outsideUp);
  REQUIRE(underlyingClicks == 1);

  disabled->setEnabled(true);
  auto insideDown = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
  auto insideUp = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
  stack.handleEvents(insideDown);
  stack.handleEvents(insideUp);
  REQUIRE(disabledClicks == 1);
  REQUIRE(underlyingClicks == 1);
}

void testDisablingCancelsHoverAndActivePointerGestures() {
  Button button(0, 0, 100, 50);
  int clicks = 0;
  button.setOnClickListener([&]() { ++clicks; });
  auto motion = mouseMotion(1, 10, 10);
  button.handleEvents(motion);
  auto mouseDown = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
  button.handleEvents(mouseDown);
  button.setEnabled(false);
  button.setEnabled(true);
  auto mouseUp = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
  button.handleEvents(mouseUp);
  REQUIRE(clicks == 0);
  REQUIRE(!button.isHovered);
  REQUIRE(!button.mousePressedInside);

  auto fingerDown = fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10);
  button.handleEvents(fingerDown);
  button.setEnabled(false);
  button.setEnabled(true);
  auto fingerUp = fingerEvent(SDL_EVENT_FINGER_UP, 10, 10);
  button.handleEvents(fingerUp);
  REQUIRE(clicks == 0);
  REQUIRE(button.activeTouchId == -1);
  click(button);
  REQUIRE(clicks == 1);
}

void testDisabledSiblingDoesNotLeaveCoveredButtonGesturesStuck() {
  for (const bool separateContent : {false, true}) {
    for (const int enabledWidth : {100, 200}) {
      View stack(0, 0, 200, 50);
      auto *enabled = new Button(0, 0, enabledWidth, 50);
      int clicks = 0;
      enabled->setOnClickListener([&]() { ++clicks; });
      if (separateContent) {
        auto *wrapper = new Button(0, 0, enabledWidth, 50);
        wrapper->setContentView(enabled);
        stack.addView(wrapper);
      } else {
        auto *wrapper = new View(0, 0, enabledWidth, 50);
        wrapper->addView(enabled);
        stack.addView(wrapper);
      }
      auto *disabled = new Button(100, 0, 100, 50);
      disabled->setPosition(100, 0, YGPositionTypeAbsolute);
      disabled->setEnabled(false);
      stack.addView(disabled);

      auto hover = mouseMotion(1, 10, 10);
      stack.handleEvents(hover);
      REQUIRE(enabled->isHovered);
      auto down = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
      REQUIRE(!stack.handleEvents(down));
      REQUIRE(enabled->mousePressedInside);
      auto coveredMotion = mouseMotion(1, 110, 10);
      REQUIRE(stack.handleEvents(coveredMotion));
      REQUIRE(enabled->isHovered == (enabledWidth == 200));
      // Retain the initiating press until release, as when dragging outside
      // an ordinary button; a covered release must clear it without a click.
      REQUIRE(enabled->mousePressedInside);
      auto coveredUp = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 110, 10);
      REQUIRE(!stack.handleEvents(coveredUp));
      REQUIRE(!enabled->mousePressedInside);
      REQUIRE(clicks == 0);

      auto touchDown = fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10);
      REQUIRE(!stack.handleEvents(touchDown));
      REQUIRE(enabled->activeTouchId == 7);
      auto otherTouchUp = fingerEvent(SDL_EVENT_FINGER_UP, 110, 10);
      otherTouchUp.tfinger.fingerID = 8;
      REQUIRE(!stack.handleEvents(otherTouchUp));
      REQUIRE(enabled->activeTouchId == 7);
      auto coveredTouchUp = fingerEvent(SDL_EVENT_FINGER_UP, 110, 10);
      REQUIRE(!stack.handleEvents(coveredTouchUp));
      REQUIRE(enabled->activeTouchId == -1);
      REQUIRE(clicks == 0);

      stack.handleEvents(hover);
      stack.handleEvents(down);
      auto up = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
      stack.handleEvents(up);
      REQUIRE(clicks == 1);
    }
  }
}
} // namespace

static void testSliderDistinguishesScrollDragAndTap() {
  ScrollView scroll(0, 0, 300, 240);
  auto *content = new View(0, 0, 300, 700);
  int changes = 0;
  auto *slider = new SnappedSlider([&](int) { ++changes; });
  slider->setPosition(0, 120, YGPositionTypeAbsolute);
  slider->setSize(300, 44);
  slider->refresh({.value = 50});
  content->addView(slider);
  scroll.setContentView(content);
  const auto send = [&](Uint32 type, int x, int y) {
    auto event = fingerEvent(type, x, y);
    scroll.handleEvents(event);
  };
  send(SDL_EVENT_FINGER_DOWN, 240, 140);
  REQUIRE(slider->value() == 50 && changes == 0);
  send(SDL_EVENT_FINGER_MOTION, 241, 138);
  REQUIRE(slider->value() == 50 && scroll.getScrollOffset() == 0);
  send(SDL_EVENT_FINGER_MOTION, 242, 100);
  REQUIRE(std::abs(scroll.getScrollOffset() - 40) < 0.01F);
  send(SDL_EVENT_FINGER_MOTION, 80, 90);
  send(SDL_EVENT_FINGER_UP, 80, 90);
  REQUIRE(slider->value() == 50 && changes == 0);
  REQUIRE(std::abs(scroll.getScrollOffset() - 50) < 0.01F);

  scroll.setScrollOffset(0);
  send(SDL_EVENT_FINGER_DOWN, 150, 140);
  send(SDL_EVENT_FINGER_MOTION, 152, 141);
  send(SDL_EVENT_FINGER_MOTION, 240, 142);
  REQUIRE(slider->value() > 50 && changes == 1);
  send(SDL_EVENT_FINGER_MOTION, 260, 50);
  send(SDL_EVENT_FINGER_UP, 260, 50);
  REQUIRE(scroll.getScrollOffset() == 0);

  const int beforeTap = changes;
  send(SDL_EVENT_FINGER_DOWN, 80, 140);
  REQUIRE(changes == beforeTap);
  send(SDL_EVENT_FINGER_UP, 80, 140);
  REQUIRE(slider->value() < 50 && changes == beforeTap + 1);
  const int beforeCancel = changes;
  send(SDL_EVENT_FINGER_DOWN, 240, 140);
  send(SDL_EVENT_FINGER_CANCELED, 240, 140);
  send(SDL_EVENT_FINGER_UP, 240, 140);
  REQUIRE(changes == beforeCancel);

  // SDL's mouse-to-touch emulation must not start a second slider gesture.
  auto synthetic = fingerEvent(SDL_EVENT_FINGER_DOWN, 150, 140);
  synthetic.tfinger.touchID = SDL_MOUSE_TOUCHID;
  slider->handleEvents(synthetic);
  synthetic.type = SDL_EVENT_FINGER_UP;
  slider->handleEvents(synthetic);
  REQUIRE(changes == beforeCancel);
}

static void testSliderCompletesChangedInteractionsOnce() {
  for (bool touch : {false, true}) {
    for (int ending = 0; ending < 6; ++ending) {
      int changes = 0, completions = 0, finalValue = 0;
      SnappedSlider slider([&](int value) { ++changes; finalValue = value; },
                           [&]() { ++completions; });
      slider.setSize(300, 44);
      slider.refresh({.minimum = 50, .maximum = 200, .step = 5, .value = 100});
      const auto send = [&](SDL_EventType mouse, SDL_EventType finger, int x) {
        auto event = touch ? fingerEvent(finger, x, 20)
                           : mouse == SDL_EVENT_MOUSE_MOTION ? mouseMotion(1, x, 20)
                                                            : mouseEvent(mouse, x, 20);
        slider.handleEvents(event);
      };
      send(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_FINGER_DOWN, 100);
      send(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_FINGER_MOTION, 180);
      send(SDL_EVENT_MOUSE_MOTION, SDL_EVENT_FINGER_MOTION, 240);
      REQUIRE(changes >= 2 && completions == 0);
      REQUIRE(finalValue == slider.value() && finalValue % 5 == 0);
      if (ending == 0) {
        send(SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_FINGER_UP, 270);
        REQUIRE(finalValue == slider.value());
      } else if (ending == 1) {
        slider.cancelPointerInput();
      } else if (ending == 2) {
        SDL_Event lost{};
        lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        slider.handleEvents(lost);
      } else if (ending == 3) {
        auto covered = touch ? fingerEvent(SDL_EVENT_FINGER_CANCELED, 270, 20)
                             : mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 270, 20);
        slider.notifyPointerEventConsumed(covered);
      } else if (ending == 4) {
        slider.refresh({.minimum = 50, .maximum = 200, .step = 5,
                        .value = finalValue, .enabled = false});
      } else {
        SDL_Event leave{};
        leave.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
        slider.handleEvents(leave);
      }
      REQUIRE(completions == 1);
      const int endedChanges = changes;
      slider.cancelPointerInput();
      send(SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_FINGER_UP, 280);
      REQUIRE(completions == 1 && changes == endedChanges);
    }
    int changes = 0, completions = 0;
    SnappedSlider slider([&](int) { ++changes; }, [&]() { ++completions; });
    slider.setSize(300, 44);
    slider.refresh({.minimum = 50, .maximum = 200, .step = 5, .value = 100});
    auto down = touch ? fingerEvent(SDL_EVENT_FINGER_DOWN, 240, 20)
                      : mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 240, 20);
    auto up = touch ? fingerEvent(SDL_EVENT_FINGER_UP, 240, 20)
                    : mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 240, 20);
    slider.handleEvents(down);
    REQUIRE(completions == 0);
    slider.handleEvents(up);
    REQUIRE(changes == 1 && completions == 1);
    slider.handleEvents(down);
    slider.handleEvents(up);
    REQUIRE(changes == 1 && completions == 1);
  }
}

static void testDisabledSiblingEndsCoveredScrollGestures() {
  for (bool touch : {false, true}) {
    View root(0, 0, 300, 300);
    auto *scroll = new ScrollView(0, 60, 200, 200);
    scroll->setPositionType(YGPositionTypeAbsolute);
    auto *content = new View(0, 0, 200, 600);
    scroll->setContentView(content);
    root.addView(scroll);
    auto *disabled = new Button(0, 0, 200, 50);
    disabled->setPositionType(YGPositionTypeAbsolute);
    disabled->setEnabled(false);
    root.addView(disabled);
    root.applyYogaLayout();
    const auto send = [&](SDL_EventType type, int y, SDL_FingerID id = 7) {
      SDL_Event event = touch ? fingerEvent(type, 20, y)
          : type == SDL_EVENT_MOUSE_MOTION ? mouseMotion(1, 20, y)
                                    : mouseEvent(type, 20, y);
      if (touch) event.tfinger.fingerID = id;
      root.handleEvents(event);
    };
    send(touch ? SDL_EVENT_FINGER_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN, 180);
    send(touch ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_MOUSE_MOTION, 100);
    REQUIRE(scroll->getScrollOffset() == 80.0F);
    send(touch ? SDL_EVENT_FINGER_UP : SDL_EVENT_MOUSE_BUTTON_UP, 25);
    if (!touch) {
      send(SDL_EVENT_MOUSE_MOTION, 80);
      REQUIRE(scroll->getScrollOffset() == 80.0F);
    }
    send(touch ? SDL_EVENT_FINGER_DOWN : SDL_EVENT_MOUSE_BUTTON_DOWN, 180, 8);
    send(touch ? SDL_EVENT_FINGER_MOTION : SDL_EVENT_MOUSE_MOTION, 120, 8);
    REQUIRE(scroll->getScrollOffset() == 140.0F);
    send(touch ? SDL_EVENT_FINGER_UP : SDL_EVENT_MOUSE_BUTTON_UP, 120, 8);
  }
}

static void testDisabledSiblingEndsCoveredRecyclerGesture() {
  for (const bool disabledRow : {false, true}) {
    View root(0, 0, 300, 400);
    auto *recycler = new RecyclerView<int>([](int a, int b) { return a == b; });
    recycler->setPosition(0, 0, YGPositionTypeAbsolute);
    recycler->setSize(200, 200);
    recycler->onCreateView = [disabledRow](const int &item) -> View * {
      if (disabledRow && item == 3) {
        auto *button = new Button();
        button->setEnabled(false);
        return button;
      }
      return new View();
    };
    recycler->onBind = [](View *, const int &, int, bool) {};
    root.addView(recycler);
    recycler->setItems(std::vector<int>{1, 2, 3, 4, 5, 6});
    int selections = 0;
    recycler->onSelected = [&](const int &, int) { ++selections; };
    auto *disabled = new Button(0, 250, 200, 50);
    disabled->setPositionType(YGPositionTypeAbsolute);
    disabled->setEnabled(false);
    root.addView(disabled);
    root.applyYogaLayout();
    auto down = fingerEvent(SDL_EVENT_FINGER_DOWN, 20, 180);
    auto move = fingerEvent(SDL_EVENT_FINGER_MOTION, 20, 100);
    auto up = fingerEvent(SDL_EVENT_FINGER_UP, 20, disabledRow ? 175 : 275);
    root.handleEvents(down);
    root.handleEvents(move);
    REQUIRE(recycler->scrollOffset == 80.0F);
    root.handleEvents(up);
    REQUIRE(selections == 0);
    // The headless mouse position is (0, 0), inside the recycler. Touch release
    // must stop suppressing genuine mouse selection even before another touch.
    auto mouseDown = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 0, 0);
    root.handleEvents(mouseDown);
    REQUIRE(selections == 1);
  }
}

static void testHidingPageCancelsChildPress() {
  View page(0, 0, 200, 200);
  auto *button = new Button(0, 0, 200, 200);
  int clicks = 0;
  button->setOnClickListener([&] { ++clicks; });
  page.addView(button);
  auto down = fingerEvent(SDL_EVENT_FINGER_DOWN, 80, 90);
  auto up = fingerEvent(SDL_EVENT_FINGER_UP, 80, 90);
  page.handleEvents(down);
  page.setVisible(false);
  page.handleEvents(up);
  page.setVisible(true);
  REQUIRE(clicks == 0);
  for (int id : {8, 9, 10}) {
    down.tfinger.fingerID = up.tfinger.fingerID = id;
    page.handleEvents(down);
    page.setVisible(true);
    page.handleEvents(up);
  }
  REQUIRE(clicks == 3);
}

static void testRecyclerOwnsPressUntilRelease() {
  RecyclerView<int> list([](int a, int b) { return a == b; });
  list.setSize(200, 205);
  list.itemHeight = 60;
  int clicked = 0;
  int selected = 0;
  list.onCreateView = [](const int &) {
    auto *row = new View();
    row->addView(new Button(0, 0, 130, 60));
    return row;
  };
  list.onBind = [&](View *row, const int &item, int, bool) {
    auto *button = static_cast<Button *>(row->getChildren().front());
    button->setOnClickListener([&, item] { clicked = item; });
  };
  list.onActivated = [&](const int &item, int) { selected = item; };
  const auto touch = [&](Uint32 type, int x, int y, SDL_FingerID id = 1) {
    auto event = fingerEvent(type, x, y);
    event.tfinger.fingerID = id;
    list.handleEvents(event);
  };
  const auto mouse = [&](SDL_EventType type, int x, int y, int button = SDL_BUTTON_LEFT) {
    auto event = mouseEvent(type, x, y);
    event.button.button = button;
    list.handleEvents(event);
  };
  list.setItems(std::vector<int>{1, 2, 3, 4, 5, 6});
  for (int button : {SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE}) {
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 180, 90, button);
    mouse(SDL_EVENT_MOUSE_BUTTON_UP, 180, 90, button);
    REQUIRE(selected == 0);
  }
  for (int y : {220, 270}) {
    touch(SDL_EVENT_FINGER_DOWN, 80, y);
    touch(SDL_EVENT_FINGER_UP, 80, y);
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 80, y);
    mouse(SDL_EVENT_MOUSE_BUTTON_UP, 80, y);
    REQUIRE(clicked == 0);
  }
  touch(SDL_EVENT_FINGER_DOWN, 80, 200);
  touch(SDL_EVENT_FINGER_UP, 80, 207);
  mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 80, 200);
  mouse(SDL_EVENT_MOUSE_BUTTON_UP, 80, 207);
  REQUIRE(clicked == 0);
  touch(SDL_EVENT_FINGER_DOWN, 80, 200, 2);
  touch(SDL_EVENT_FINGER_UP, 80, 200, 2);
  REQUIRE(clicked == 4 && selected == 0);
  clicked = 0;
  touch(SDL_EVENT_FINGER_DOWN, 80, 90);
  touch(SDL_EVENT_FINGER_MOTION, 80, 65);
  touch(SDL_EVENT_FINGER_DOWN, 80, 90, 2);
  touch(SDL_EVENT_FINGER_UP, 80, 90, 2);
  touch(SDL_EVENT_FINGER_MOTION, 80, 50);
  touch(SDL_EVENT_FINGER_UP, 80, 50);
  REQUIRE(clicked == 0 && selected == 0);
  REQUIRE(std::abs(list.scrollOffset - 40) < 0.001F);

  const std::vector<int> next{11, 12, 13, 14, 15, 16};
  list.setItems(next);
  touch(SDL_EVENT_FINGER_DOWN, 180, 90);
  list.setItemProvider(6, [&](int index) -> const int & { return next[index]; });
  touch(SDL_EVENT_FINGER_UP, 180, 90);
  touch(SDL_EVENT_FINGER_DOWN, 180, 90);
  list.setItems(std::vector<int>{21, 22, 23, 24, 25, 26});
  touch(SDL_EVENT_FINGER_UP, 180, 90);
  touch(SDL_EVENT_FINGER_DOWN, 80, 90);
  list.clear();
  list.setItems(next);
  touch(SDL_EVENT_FINGER_UP, 80, 90);
  REQUIRE(clicked == 0 && selected == 0);
  touch(SDL_EVENT_FINGER_DOWN, 80, 90);
  touch(SDL_EVENT_FINGER_UP, 80, 90);
  REQUIRE(clicked == 12 && selected == 0);
}

static void testRecyclerAllowsTapJitterAtDifferentScreenSizes() {
  const int originalWidth = rendering::render_width;
  const int originalHeight = rendering::render_height;
  const float originalScaleX = rendering::ui_scale_x;
  const float originalScaleY = rendering::ui_scale_y;
  for (const auto [width, height] : {std::pair{1080, 2186},
                                   std::pair{2186, 1080},
                                   std::pair{1170, 2532}}) {
    rendering::render_width = width;
    rendering::render_height = height;
    rendering::ui_scale_x = rendering::ui_scale_y =
        static_cast<float>(width) / (width < height ? 1080.0F : 1920.0F);
    const auto send = [](RecyclerView<int> &list, Uint32 type, float x, float y) {
      SDL_Event event{};
      event.type = type;
      event.tfinger.touchID = 1;
      event.tfinger.fingerID = 0; // Android's first pointer.
      event.tfinger.x = x * rendering::ui_scale_x / rendering::render_width;
      event.tfinger.y = y * rendering::ui_scale_y / rendering::render_height;
      list.handleEvents(event);
    };
    for (const float jitter : {0.0F, 1.0F, 5.0F, 10.0F}) {
      RecyclerView<int> list([](int a, int b) { return a == b; });
      list.setSize(200, 200);
      list.itemHeight = 60;
      list.onCreateView = [](const int &) { return new View(); };
      list.onBind = [](View *, const int &, int, bool) {};
      list.setItems(std::vector<int>{1, 2, 3, 4, 5, 6});
      int selections = 0;
      list.onSelected = [&](const int &, int index) {
        REQUIRE(index == 1);
        ++selections;
      };
      send(list, SDL_EVENT_FINGER_DOWN, 80, 90);
      // Android can report motion even when the coordinates are unchanged.
      send(list, SDL_EVENT_FINGER_MOTION, 80 + jitter, 90 - jitter);
      REQUIRE(list.scrollOffset == 0.0F);
      send(list, SDL_EVENT_FINGER_UP, 80 + jitter, 90 - jitter);
      REQUIRE(selections == 1);

      send(list, SDL_EVENT_FINGER_DOWN, 80, 90);
      send(list, SDL_EVENT_FINGER_MOTION, 80, 85);
      send(list, SDL_EVENT_FINGER_MOTION, 80, 80);
      REQUIRE(list.scrollOffset == 0.0F);
      send(list, SDL_EVENT_FINGER_MOTION, 80, 70);
      REQUIRE(std::abs(list.scrollOffset - 20.0F) < 0.001F);
      send(list, SDL_EVENT_FINGER_UP, 80, 70);
      REQUIRE(selections == 1);
    }
  }
  rendering::render_width = originalWidth;
  rendering::render_height = originalHeight;
  rendering::ui_scale_x = originalScaleX;
  rendering::ui_scale_y = originalScaleY;
}

static void testRecyclerDistinguishesDirectSelectionFromBrowsing() {
  RecyclerView<int> list([](int a, int b) { return a == b; });
  list.setSize(200, 200);
  list.itemHeight = 60;
  list.onCreateView = [](const int &) { return new View(); };
  list.onBind = [](View *, const int &, int, bool) {};
  list.setItems(std::vector<int>{1, 2, 3, 4, 5, 6});
  int direct = 0;
  int browsed = 0;
  list.onSelected = [&](const int &, int) { ++browsed; };
  list.onActivated = [&](const int &, int) { ++direct; };
  auto click = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 80, 90);
  list.handleEvents(click);
  REQUIRE(direct == 1 && browsed == 0);
  auto down = fingerEvent(SDL_EVENT_FINGER_DOWN, 80, 90);
  auto up = fingerEvent(SDL_EVENT_FINGER_UP, 80, 90);
  list.handleEvents(down);
  list.handleEvents(up);
  REQUIRE(direct == 2 && browsed == 0);
  SDL_Event key{};
  key.type = SDL_EVENT_KEY_DOWN;
  key.key.key = SDLK_DOWN;
  list.handleEvents(key);
  REQUIRE(direct == 2 && browsed == 0); // Raw events no longer move unfocused lists.
  REQUIRE(list.navigate(NavigationAction::Down, 1));
  REQUIRE(direct == 2 && browsed == 1);
  SDL_Event wheel{};
  wheel.type = SDL_EVENT_MOUSE_WHEEL;
  wheel.wheel.mouse_x = 80;
  wheel.wheel.mouse_y = 90;
  wheel.wheel.y = -1;
  list.handleEvents(wheel);
  list.handleEvents(down);
  auto drag = fingerEvent(SDL_EVENT_FINGER_MOTION, 80, 50);
  list.handleEvents(drag);
  auto dragEnd = fingerEvent(SDL_EVENT_FINGER_UP, 80, 50);
  list.handleEvents(dragEnd);
  REQUIRE(direct == 2 && browsed == 1);
  REQUIRE(list.navigate(NavigationAction::Confirm, 1));
  REQUIRE(direct == 3 && browsed == 1);
  // A checklist has activation callbacks only. Moving its cursor should
  // never toggle the rows traversed to reach the target.
  list.onSelected = {};
  list.selectedIndex = -1;
  REQUIRE(list.navigate(NavigationAction::Steps, 4));
  REQUIRE(list.selectedIndex == 3 && direct == 3);
  REQUIRE(list.navigate(NavigationAction::Confirm, 1) && direct == 4);
}

static void testRecyclerBrowsingEmptyAndSingleRows() {
  RecyclerView<int> list([](int a, int b) { return a == b; });
  list.setSize(200, 120);
  list.itemHeight = 40;
  list.onCreateView = [](const int &) { return new View(); };
  int selections = 0;
  list.onSelected = [&](const int &, int) { ++selections; };
  REQUIRE(!list.navigate(NavigationAction::Down, 1));
  REQUIRE(list.selectedIndex == -1 && selections == 0);
  list.setItems(std::vector<int>{1});
  REQUIRE(list.navigate(NavigationAction::Down, 1));
  REQUIRE(list.navigate(NavigationAction::Down, 1));
  REQUIRE(list.selectedIndex == 0 && selections == 1);
}

static void testSceneOwnedBrowsing() {
  RecyclerView<int> list([](int a, int b) { return a == b; });
  list.setSize(200, 120);
  list.itemHeight = 40;
  list.onCreateView = [](const int &) { return new View(); };
  list.setItems(std::vector<int>{1, 2, 3, 4, 5, 6});
  list.keyboardNavigationEnabled = false;
  std::vector<int> changes;
  list.onActivated = [&](const int &, int) { REQUIRE(false); };
  list.onSelected = [&](const int &item, int) { changes.push_back(item); };
  list.onUnselected = [&](const int &item, int) { changes.push_back(-item); };
  SDL_Event key{};
  key.type = SDL_EVENT_KEY_DOWN;
  key.key.key = SDLK_DOWN;
  list.handleEvents(key);
  REQUIRE(changes.empty() && list.selectedIndex == -1);
  list.browseTo(5);
  REQUIRE(list.scrollOffset == 120 && list.getViewByIndex(5));
  list.revealIndex(1);
  REQUIRE(list.scrollOffset == 40 && list.selectedIndex == 5);
  list.browseTo(1);
  list.browseTo(6);
  REQUIRE((changes == std::vector<int>{6, -6, 2}));
  REQUIRE(list.selectedIndex == 1);
}

static Button *navigationButton(View &parent, int x, int y, int w = 96, int h = 44) {
  auto *button = new Button(x, y, w, h);
  button->setPosition(x, y, YGPositionTypeAbsolute);
  button->setOnClickListener([] {});
  parent.addView(button);
  return button;
}

static void testGeometricFocusOrderAndDirections() {
  using A = NavigationAction;
  View root(0, 0, 720, 420);
  const std::array<View *, 1> roots{&root};
  FocusNavigation navigation;
  auto move = [&](A action) { return navigation.handle(roots, action); };
  auto *d = navigationButton(root, 198, 90);
  auto *b = navigationButton(root, 200, 10, 84, 56);
  auto *a = navigationButton(root, 14, 16);
  auto *c = navigationButton(root, 10, 90);
  auto *disabled = navigationButton(root, 120, 16, 60);
  disabled->setEnabled(false);
  auto *hidden = new View(0, 0, 320, 300);
  hidden->setPosition(0, 0, YGPositionTypeAbsolute);
  root.addView(hidden);
  navigationButton(*hidden, 4, 0);
  hidden->setVisible(false);
  navigationButton(root, 110, 0)->setDisplay(YGDisplayNone);
  navigationButton(root, 10, 1, 0);
  navigationButton(root, 100, 0)->setOnClickListener({});
  root.applyYogaLayout();
  for (auto *expected : {a, b, c, d, a}) {
    REQUIRE(move(A::Next));
    REQUIRE(navigation.focused() == expected && expected->hasKeyboardFocus());
  }
  REQUIRE(move(A::Previous) && navigation.focused() == d);
  REQUIRE(move(A::Up) && navigation.focused() == b);
  REQUIRE(move(A::Left) && navigation.focused() == a);
  REQUIRE(move(A::Down) && navigation.focused() == c);
  REQUIRE(move(A::Right) && navigation.focused() == d);
  REQUIRE(move(A::Right) && navigation.focused() == d);
  int backs = 0;
  a->setBackAction();
  a->setOnClickListener([&] { ++backs; });
  REQUIRE(move(A::Back) && backs == 1 && navigation.focused() == d);
  a->setEnabled(false);
  REQUIRE(!move(A::Back) && backs == 1);
  a->setEnabled(true);
  int clicks = 0;
  d->setOnClickListener([&] { ++clicks; });
  REQUIRE(move(A::Confirm) && clicks == 1);
  d->setEnabled(false);
  move(A::Confirm);
  REQUIRE(clicks == 1 && !d->hasKeyboardFocus());
  d->setEnabled(true);
  d->setFocusOrder(1);
  b->setFocusOrder(2);
  navigation.reset();
  for (auto *expected : {d, b, a, c}) {
    REQUIRE(move(A::Next) && navigation.focused() == expected);
  }
  REQUIRE(move(A::Right) && navigation.focused() == d);
  navigation.reset();
  b->setFocusOrder(1);
  REQUIRE(move(A::Next) && navigation.focused() == b);
  REQUIRE(move(A::Next) && navigation.focused() == d);
  b->setFocusOrder(std::nullopt);
  d->setFocusOrder(std::nullopt);
  navigation.reset();
  REQUIRE(move(A::Next) && navigation.focused() == a);
  navigation.reset();
  a->setPosition(16, 180, YGPositionTypeAbsolute);
  root.applyYogaLayout();
  REQUIRE(move(A::Previous) && navigation.focused() == a);
}

static void testFocusScopesAndLifetimes() {
  using A = NavigationAction;
  View root(0, 0, 640, 480);
  auto *opener = navigationButton(root, 20, 20);
  auto *dialog = new BlockingOverlayView(0, 0, 640, 480);
  root.addView(dialog);
  dialog->setVisible(false);
  auto *first = navigationButton(*dialog, 100, 100);
  auto *second = navigationButton(*dialog, 210, 100);
  auto *portal = new OverlayPortal(0, 0, 640, 480);
  portal->setPosition(0, 0, YGPositionTypeAbsolute);
  root.addView(portal);
  View menu(0, 0, 320, 200);
  auto *choice = navigationButton(menu, 20, 20);
  opener->setOnClickListener([&] { dialog->setVisible(true); });
  second->setOnClickListener([&] { portal->present(&menu); });
  choice->setOnClickListener([&] { portal->dismiss(&menu); });
  dialog->setOnNavigationBack([&] { dialog->setVisible(false); });
  const std::array<View *, 1> roots{&root};
  FocusNavigation navigation;
  int shortcuts = 0;
  const auto extension = root.addNavigationExtension([&](A action, int, View *target) {
    if (action != A::SwitchTab) return false;
    REQUIRE(target == opener);
    ++shortcuts;
    return true;
  });
  opener->addNavigationExtension([](A, int, View *) { return false; });
  auto move = [&](A action) {
    navigation.handle(roots, action);
    navigation.refresh(roots);
    return navigation.focused();
  };
  REQUIRE(move(A::Next) == opener);
  REQUIRE(move(A::SwitchTab) == opener && shortcuts == 1);
  const auto local = opener->addNavigationExtension([](A action, int, View *) {
    return action == A::SwitchTab;
  });
  REQUIRE(move(A::SwitchTab) == opener && shortcuts == 1);
  opener->removeNavigationExtension(local);
  REQUIRE(move(A::Confirm) == first);
  REQUIRE(move(A::SwitchTab) == first && shortcuts == 1);
  opener->setBackAction();
  REQUIRE(move(A::Previous) == second);
  REQUIRE(move(A::Confirm) == choice);
  REQUIRE(move(A::Next) == choice);
  REQUIRE(move(A::Confirm) == second);
  REQUIRE(move(A::Back) == opener);
  opener->setBackAction(false);
  root.removeNavigationExtension(extension);
  REQUIRE(move(A::SwitchTab) == opener && shortcuts == 1);
  // Pointer-opened dialogs have no keyboard opener. Their first Tab should
  // enter at the edge, and Confirm should not fire an arbitrary action.
  navigation.reset();
  dialog->setVisible(true);
  REQUIRE(move(A::Next) == first);
  navigation.reset();
  REQUIRE(move(A::Previous) == second);
  navigation.reset();
  int clicks = 0;
  first->setOnClickListener([&] { ++clicks; });
  REQUIRE(move(A::Confirm) == first && clicks == 0);
  REQUIRE(move(A::Confirm) == first && clicks == 1);
  REQUIRE(move(A::Back) == nullptr);
  REQUIRE(move(A::Next) == opener);

  std::uint64_t stateful = 0, later = 0;
  int seen = 0;
  stateful = opener->addNavigationExtension([&, count = 0](A, int, View *) mutable {
    seen = ++count;
    if (seen == 2) {
      opener->removeNavigationExtension(stateful);
      opener->removeNavigationExtension(later);
    }
    return false;
  });
  later = opener->addNavigationExtension([&](A, int, View *) {
    REQUIRE(seen == 1);
    return false;
  });
  REQUIRE(move(A::CycleTab) == opener && seen == 1);
  REQUIRE(move(A::CycleTab) == opener && seen == 2);
  REQUIRE(move(A::CycleTab) == opener && seen == 2);
  opener->setOnClickListener([&] { root.clearChildren(); });
  REQUIRE(move(A::Confirm) == nullptr);
  auto *replacement = navigationButton(root, 120, 10);
  REQUIRE(move(A::Next) == replacement);
  replacement->addNavigationExtension([&](A, int, View *) {
    root.clearChildren();
    return false;
  });
  REQUIRE(move(A::Next) == nullptr);
}

static void testFocusAfterRebuildingControls() {
  using A = NavigationAction;
  View root(0, 0, 400, 500);
  const std::array<View *, 1> roots{&root};
  FocusNavigation navigation;
  auto build = [&](int y) {
    root.clearChildren();
    navigationButton(root, 10, 10)->setDefaultFocus();
    auto *button = navigationButton(root, 10, y);
    button->setName("retained-setting");
    root.applyYogaLayout();
    return button;
  };
  auto *old = build(120);
  REQUIRE(navigation.handle(roots, A::Down) && navigation.focused() == old);
  auto *replacement = build(180);
  navigation.refresh(roots);
  REQUIRE(navigation.focused() == replacement);
  replacement->setEnabled(false);
  int otherClicks = 0;
  static_cast<Button *>(root.getChildren().front())->setOnClickListener([&] { ++otherClicks; });
  navigation.handle(roots, A::Confirm);
  REQUIRE(otherClicks == 0 && !replacement->hasKeyboardFocus());
  navigation.reset();
  navigation.refresh(roots);
  REQUIRE(navigation.focused() == nullptr);
}

static void testScrollingAndSliderFocus() {
  using A = NavigationAction;
  View root(0, 0, 600, 400);
  auto *scroll = new ScrollView(0, 0, 400, 150);
  root.addView(scroll);
  auto *content = new View(0, 0, 400, 600);
  auto *first = navigationButton(*content, 10, 8);
  auto *last = navigationButton(*content, 10, 520);
  scroll->setContentView(content);
  int change = 0, finish = 0;
  auto *slider = new SnappedSlider([&](int value) { change = value; }, [&] { ++finish; });
  slider->refresh({.minimum = 10, .maximum = 30, .step = 5, .value = 20});
  slider->setSize(260, 50);
  root.addView(slider);
  root.applyYogaLayout();
  const std::array<View *, 1> roots{&root};
  FocusNavigation navigation;
  auto move = [&](A action, int count = 1) { return navigation.handle(roots, action, count); };
  REQUIRE(move(A::Next) && navigation.focused() == first);
  REQUIRE(move(A::Down) && navigation.focused() == last);
  REQUIRE(last->getY() >= scroll->getY() && last->getY() + last->getHeight() <= scroll->getY() + scroll->getHeight());
  REQUIRE(move(A::Next) && navigation.focused() == slider);
  REQUIRE(move(A::Right) && change == 25 && finish == 1);
  REQUIRE(move(A::Confirm));
  REQUIRE(move(A::Steps, -4) && change == 10 && finish == 2);
  REQUIRE(move(A::Left) && finish == 2);
  REQUIRE(move(A::Back) && navigation.focused() == slider);
  REQUIRE(move(A::Steps) && navigation.focused() == first && scroll->getScrollOffset() <= 8);
}

static void testNavigationMayDestroyDispatchingViews() {
  for (const bool touch : {false, true}) {
    for (const bool throughButtonContent : {false, true}) {
      auto root = std::make_unique<View>();
      auto *navigation = new Button(0, 0, 100, 50);
      if (throughButtonContent) {
        auto *owner = new Button(0, 0, 100, 50);
        owner->setContentView(navigation);
        root->addView(owner);
      } else {
        root->addView(navigation);
      }
      int clicks = 0;
      navigation->setOnClickListener([&] {
        ++clicks;
        root.reset(); // Scene navigation synchronously destroys its views.
      });
      auto down = touch ? fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10)
                        : mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
      auto up = touch ? fingerEvent(SDL_EVENT_FINGER_UP, 10, 10)
                      : mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
      REQUIRE(!root->handleEvents(down));
      REQUIRE(!root->handleEvents(up));
      REQUIRE(!root && clicks == 1);
    }

    auto root = std::make_unique<View>();
    auto *navigation = new Button(0, 0, 100, 50);
    root->addView(navigation);
    auto down = touch ? fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10)
                      : mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
    auto up = touch ? fingerEvent(SDL_EVENT_FINGER_UP, 10, 10)
                    : mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
    int clicks = 0;
    navigation->setOnClickListener([&] {
      if (++clicks == 1) {
        REQUIRE(!root->handleEvents(down));
        REQUIRE(!root->handleEvents(up));
      } else {
        root.reset(); // Invalidate both nested event dispatch frames.
      }
    });
    REQUIRE(!root->handleEvents(down));
    REQUIRE(!root->handleEvents(up));
    REQUIRE(!root && clicks == 2);
  }
}

void testCancelledTouchDoesNotClick() {
  Button button(0, 0, 100, 50);
  int clicks = 0;
  button.setOnClickListener([&] { ++clicks; });
  auto down = fingerEvent(SDL_EVENT_FINGER_DOWN, 10, 10);
  auto cancel = fingerEvent(SDL_EVENT_FINGER_CANCELED, 10, 10);
  auto up = fingerEvent(SDL_EVENT_FINGER_UP, 10, 10);
  button.handleEvents(down);
  button.handleEvents(cancel);
  button.handleEvents(up);
  REQUIRE(clicks == 0 && button.activeTouchId == SDL_FingerID(-1));
  button.handleEvents(down);
  button.handleEvents(up);
  REQUIRE(clicks == 1);
}

void testRecyclerSkipsSectionHeadings() {
  RecyclerView<int> list([](int a, int b) { return a == b; });
  list.setSize(200, 200);
  list.itemHeight = 40;
  list.onCreateView = [](const int &) { return new View(); };
  list.onBind = [](View *, const int &, int, bool) {};
  list.setItems(std::vector<int>{1, 0, 2});
  list.isSelectable = [](const int &item, int) { return item != 0; };
  int selected = -1;
  list.onSelected = [&](const int &, int index) { selected = index; };
  list.selectedIndex = 0;
  list.navigate(NavigationAction::Down, 1);
  REQUIRE(selected == 2 && list.selectedIndex == 2);
  list.navigate(NavigationAction::Up, 1);
  REQUIRE(selected == 0 && list.selectedIndex == 0);
  list.navigate(NavigationAction::Up, 1);
  REQUIRE(selected == 2 && list.selectedIndex == 2);
  auto down = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 30, 60);
  auto up = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 30, 60);
  list.handleEvents(down);
  list.handleEvents(up);
  REQUIRE(list.selectedIndex == 2);
  list.isSelectable = [](const int &, int) { return false; };
  list.navigate(NavigationAction::Up, 1);
  REQUIRE(list.selectedIndex == -1);
}

void testProgrammaticWidgetChangesWakePresentationOnce() {
  Button button(0, 0, 100, 50);
  auto before = ui::revisions();
  button.setEnabled(false);
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  button.setEnabled(false);
  REQUIRE(ui::revisions() == before);
  button.setBackgroundColors(Color(10, 20, 30), Color(20, 30, 40), Color(30, 40, 50));
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  button.setBackgroundColors(Color(10, 20, 30), Color(20, 30, 40), Color(30, 40, 50));
  REQUIRE(ui::revisions() == before);
  button.setBorderColors(Color(11, 22, 33), Color(22, 33, 44), Color(33, 44, 55));
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  button.setBorderColors(Color(11, 22, 33), Color(22, 33, 44), Color(33, 44, 55));
  REQUIRE(ui::revisions() == before);
  button.setStyledBorderWidth(2);
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  button.setStyledBorderWidth(2);
  REQUIRE(ui::revisions() == before);

  SnappedSlider slider;
  before = ui::revisions();
  slider.refresh({.minimum = 0, .maximum = 100, .step = 10, .value = 23});
  REQUIRE(slider.value() == 20 && ui::revisions() != before);
  before = ui::revisions();
  slider.refresh({.minimum = 100, .maximum = 0, .step = 10, .value = 22});
  REQUIRE(slider.value() == 20 && ui::revisions() == before);
  slider.refresh({.minimum = 0, .maximum = 100, .step = 10, .value = 22, .enabled = false});
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  slider.refresh({.minimum = 0, .maximum = 100, .step = 10, .value = 20, .enabled = false});
  REQUIRE(ui::revisions() == before);

  ScrollView scroll(0, 0, 100, 50);
  scroll.setContentView(new View(0, 0, 100, 500));
  before = ui::revisions();
  scroll.setContentView(nullptr);
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  scroll.setContentView(nullptr);
  REQUIRE(ui::revisions() == before);

  OverlayPortal portal;
  View overlay;
  before = ui::revisions();
  portal.present(&overlay);
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  portal.present(&overlay);
  REQUIRE(ui::revisions() == before);
  portal.dismiss(&overlay);
  REQUIRE(ui::revisions() != before);
  before = ui::revisions();
  portal.dismiss(&overlay);
  REQUIRE(ui::revisions() == before);
}

void testThemedButtonChangesWakePresentationAndThenSettle() {
  Button button(0, 0, 100, 50);
  std::array<Color, 6> colors{Color(10, 20, 30), Color(20, 30, 40),
      Color(30, 40, 50), Color(40, 50, 60), Color(50, 60, 70), Color(60, 70, 80)};
  button.setThemedBackgroundColors([&] { return colors[0]; },
      [&] { return colors[1]; }, [&] { return colors[2]; });
  button.setThemedBorderColors([&] { return colors[3]; },
      [&] { return colors[4]; }, [&] { return colors[5]; });
  button.setStyledBorderWidth(2);
  REQUIRE(button.getContentView() == nullptr);
  ui::PresentationSchedule schedule;
  schedule.didPresent(ui::revisions(), {}, 100);
  REQUIRE(!schedule.shouldRender(101));
  for (auto &color : colors) {
    ++color.r;
    button.propagateThemeChange();
    REQUIRE(schedule.shouldRender(101));
    schedule.didPresent(ui::revisions(), {}, 101);
    button.propagateThemeChange();
    REQUIRE(!schedule.shouldRender(102));
  }
}

void testHiddenAndClippedPreviewsDoNotKeepDrawing() {
  KeybombPreviewView preview(Judgement::PGreat, [] { return keybomb::Style{}; });
  preview.setSize(200, 100);
  RecordingBackend backend;
  rendering::UiBatchRenderer renderer(backend);
  RenderContext context(renderer);
  const auto demandFor = [&](bool visible, bool clipped) {
    preview.setVisible(visible);
    ui::FrameDemand demand;
    ui::FrameDemandScope demandScope(demand);
    RenderContext::UiBatchScope batch(context);
    if (clipped) {
      ScissorScope clip(context, 300, 300, 10, 10);
      preview.render(context);
    } else {
      preview.render(context);
    }
    return demand;
  };
  REQUIRE(demandFor(true, false).animation);
  REQUIRE(!demandFor(false, false).animation);
  REQUIRE(!demandFor(true, true).animation);
}

static void testControlNavigation() {
  testGeometricFocusOrderAndDirections();
  testFocusScopesAndLifetimes();
  testFocusAfterRebuildingControls();
  testScrollingAndSliderFocus();
  testNavigationMayDestroyDispatchingViews();
}

int main(int argc, char **argv) {
  if (argc == 2 && std::string(argv[1]) == "--navigation-only") {
    testControlNavigation();
    return 0;
  }
  const bool renderOnly = argc == 2 && std::string(argv[1]) == "--render-only";
  const bool metalOnly = argc == 2 && std::string(argv[1]) == "--metal-only";
  if (!renderOnly && !metalOnly) {
    testSliderDistinguishesScrollDragAndTap();
    testSliderCompletesChangedInteractionsOnce();
    testProgrammaticWidgetChangesWakePresentationOnce();
    testThemedButtonChangesWakePresentationAndThenSettle();
    testControlNavigation();
    testRecyclerDistinguishesDirectSelectionFromBrowsing();
    testRecyclerBrowsingEmptyAndSingleRows();
    testSceneOwnedBrowsing();
    testRecyclerSkipsSectionHeadings();
    testCancelledTouchDoesNotClick();
    testDisabledSiblingDoesNotLeaveCoveredButtonGesturesStuck();
    testDisabledSiblingEndsCoveredScrollGestures();
    testDisabledSiblingEndsCoveredRecyclerGesture();
    testHidingPageCancelsChildPress();
    testRecyclerOwnsPressUntilRelease();
    testRecyclerAllowsTapJitterAtDifferentScreenSizes();
    testDisabledButtonBlocksUnderlyingPointerActions();
    testDisablingCancelsHoverAndActivePointerGestures();
  }
  bgfx::Init init;
  init.type = metalOnly ? bgfx::RendererType::Metal : bgfx::RendererType::Noop;
  init.fallback = false;
  init.resolution.width = metalOnly ? 0 : 64;
  init.resolution.height = metalOnly ? 0 : 64;
  REQUIRE(bgfx::init(init));
  if (metalOnly) {
    testDisabledButtonContentPixels();
  } else {
    testHiddenAndClippedPreviewsDoNotKeepDrawing();
    testDisabledButtonDimsWholeContentAndRestoresFollowingViews();
  }
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
  if (renderOnly || metalOnly) {
    return 0;
  }
  testTouchReleaseClearsHoverBeforeClick();
  Button button(0, 0, 100, 50);
  int clicks = 0;
  button.setOnClickListener([&]() { ++clicks; });

  button.setEnabled(false);
  REQUIRE(!button.isEnabled());
  click(button);
  REQUIRE(clicks == 0);

  button.setEnabled(true);
  REQUIRE(button.isEnabled());
  click(button);
  REQUIRE(clicks == 1);

  auto down = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
  auto up = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
  button.handleEvents(down);
  button.setEnabled(false);
  button.handleEvents(up);
  REQUIRE(clicks == 1);

  Button trackpadButton(0, 0, 100, 50);
  int trackpadClicks = 0;
  trackpadButton.setOnClickListener([&]() { ++trackpadClicks; });
  auto syntheticDown =
      mouseSynthesizedFingerEvent(SDL_EVENT_FINGER_DOWN, 0.005F, 0.01F);
  auto mouseDown = mouseEvent(SDL_EVENT_MOUSE_BUTTON_DOWN, 10, 10);
  auto syntheticUp =
      mouseSynthesizedFingerEvent(SDL_EVENT_FINGER_UP, 0.005F, 0.01F);
  auto mouseUp = mouseEvent(SDL_EVENT_MOUSE_BUTTON_UP, 10, 10);
  trackpadButton.handleEvents(syntheticDown);
  trackpadButton.handleEvents(mouseDown);
  trackpadButton.handleEvents(syntheticUp);
  trackpadButton.handleEvents(mouseUp);
  REQUIRE(trackpadClicks == 1);
  return 0;
}
