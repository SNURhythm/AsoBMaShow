#include "scene/SceneNavigation.h"
#include "input/InputDeviceRegistry.h"
#include "view/Button.h"
#include "view/BlockingOverlayView.h"

#include <cstdlib>
#include <iostream>

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width, window_height = design_height;
int render_width = design_width, render_height = design_height;
float widthScale = 1, heightScale = 1, ui_scale_x = 1, ui_scale_y = 1;
int ui_offset_x = 0, ui_offset_y = 0;
int ui_view_width = design_width, ui_view_height = design_height;
}

class Backend final : public IInputBackend {
public:
  explicit Backend(input::InputBackendSink sink) : IInputBackend(std::move(sink)) {}
  bool start(std::string &) override { return true; }
  void stop() override {}
  void pump() override {}
  void send(const input::PhysicalControl &control, bool down) {
    publishInput({.control = control, .normalizedValue = down ? 1.F : 0.F});
  }
};

class ApplicationContext {
public:
  std::atomic<bool> appInBackground = false;
  struct {
    int skinMusicSelectInput = 0, skinMusicSelectScrollDurationLow = 300;
    int skinMusicSelectScrollDurationHigh = 50, skinMusicSelectAnalogTicksPerScroll = 3;
  } settings;
  InputProfile inputProfile = makeDefaultInputProfile();
  std::uint64_t inputProfileRevision = 0;
  Backend *backend = nullptr;
  InputDeviceRegistry inputDeviceRegistry{{[this](input::InputBackendSink sink) {
    auto result = std::make_unique<Backend>(std::move(sink));
    backend = result.get();
    return result;
  }}};
};

class Scene {
public:
  bool interactive = true;
  bool explicitFocus = false;
  std::vector<View *> views;
  bool controlNavigationEnabled() const { return interactive; }
  bool requiresExplicitControlFocus() const { return explicitFocus; }
  void appendNavigationRoots(std::vector<View *> &roots) {
    roots.insert(roots.end(), views.begin(), views.end());
  }
};

#include "scene_navigation.inc"

namespace {
#define CHECK(expression) do { if (!(expression)) { \
  std::cerr << "line " << __LINE__ << ": " #expression << '\n'; std::exit(1); \
} } while (false)

input::PhysicalControl button(int index, input::DeviceClass device = input::DeviceClass::Joystick) {
  return {.deviceId = "controller", .deviceClass = device,
          .kind = input::ControlKind::Button, .index = index};
}

struct Menu {
  ApplicationContext context;
  Button start{0, 0, 180, 45}, settings{0, 50, 180, 45};
  Button tutorial{0, 100, 180, 45}, notice{0, 150, 180, 45};
  Scene scene{.views = {&notice, &tutorial, &settings, &start}};
  SceneNavigation navigation{context};
  int starts = 0, opens = 0, replays = 0, notices = 0;
  Menu() {
    start.setDefaultFocus();
    start.setOnClickListener([this] { ++starts; });
    settings.setOnClickListener([this] { ++opens; });
    tutorial.setOnClickListener([this] { ++replays; });
    notice.setOnClickListener([this] { ++notices; });
    using Kind = input::LogicalActionKind;
    context.inputProfile.bindings.push_back({.action = {Kind::ScratchCounterClockwise}, .control = button(0)});
    context.inputProfile.bindings.push_back({.action = {Kind::Start}, .control = button(1)});
    context.inputProfile.bindings.push_back({.action = {Kind::Lane, 0}, .control = button(2)});
    navigation.attach(&scene);
  }

  bool key(SDL_Keycode key, SDL_Keymod mod = 0, bool repeat = false) {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.key = key;
    if (key == SDLK_S) event.key.scancode = SDL_SCANCODE_S;
    event.key.mod = mod;
    event.key.repeat = repeat;
    const bool handled = navigation.handleEvent(event);
    navigation.refresh();
    event.type = SDL_EVENT_KEY_UP;
    navigation.handleEvent(event);
    navigation.refresh();
    return handled;
  }
  void tap(input::PhysicalControl control) {
    context.backend->send(control, true);
    context.backend->send(control, false);
    context.inputDeviceRegistry.pump();
    navigation.update();
  }
};

void keyboardAndReplayVisibility() {
  Menu menu;
  menu.tutorial.setVisible(false);
  CHECK(menu.key(SDLK_RETURN) && menu.starts == 1);
  CHECK(menu.key(SDLK_DOWN) && menu.settings.hasKeyboardFocus() && !menu.opens);
  CHECK(menu.key(SDLK_KP_ENTER) && menu.opens == 1);
  CHECK(menu.key(SDLK_DOWN) && menu.notice.hasKeyboardFocus());
  CHECK(menu.key(SDLK_SPACE) && menu.notices == 1 && !menu.replays);
  CHECK(menu.key(SDLK_UP) && menu.settings.hasKeyboardFocus());
  menu.tutorial.setVisible(true);
  CHECK(menu.key(SDLK_DOWN) && menu.tutorial.hasKeyboardFocus());
  CHECK(menu.key(SDLK_RETURN) && menu.replays == 1);
  menu.navigation.attach(&menu.scene);
  CHECK(menu.key(SDLK_TAB) && menu.start.hasKeyboardFocus());
  CHECK(menu.key(SDLK_TAB, SDL_KMOD_SHIFT) && menu.notice.hasKeyboardFocus());
}

void controllerAndSceneChanges() {
  Menu menu;
  menu.tap(button(0));
  CHECK(menu.settings.hasKeyboardFocus());
  menu.context.backend->send(button(1), true);
  menu.context.inputDeviceRegistry.pump();
  menu.navigation.update();
  menu.navigation.update();
  CHECK(menu.opens == 1);
  menu.tap(button(SDL_GAMEPAD_BUTTON_DPAD_DOWN, input::DeviceClass::GameController));
  menu.tap(button(SDL_GAMEPAD_BUTTON_SOUTH, input::DeviceClass::GameController));
  CHECK(menu.replays == 1 && menu.opens == 1);
  menu.scene.interactive = false;
  menu.tap(button(2));
  CHECK(!menu.key(SDLK_RETURN) && menu.replays == 1 && !menu.starts);
  menu.scene.interactive = true;
  menu.tap(button(2));
  CHECK(menu.starts == 1);
  menu.navigation.detach(&menu.scene);
  menu.tap(button(2));
  CHECK(menu.starts == 1 && !menu.start.hasKeyboardFocus());
}

void activeProfileEditsRefreshTheAttachedMenu() {
  Menu menu;
  const auto east = button(SDL_GAMEPAD_BUTTON_EAST, input::DeviceClass::GameController);
  menu.context.inputProfile.bindings.push_back(
      {.action = {input::LogicalActionKind::Start}, .control = east});
  ++menu.context.inputProfileRevision;
  menu.tap(east);
  CHECK(menu.starts == 1);
  // A queued press from the old map must not fire after removing a binding.
  menu.context.backend->send(east, true);
  menu.context.inputDeviceRegistry.pump();
  menu.context.inputProfile.bindings.pop_back();
  ++menu.context.inputProfileRevision;
  menu.navigation.update();
  menu.tap(east);
  CHECK(menu.starts == 1);
  menu.context.inputProfile.bindings.push_back(
      {.action = {input::LogicalActionKind::Lane, 0}, .control = east});
  ++menu.context.inputProfileRevision;
  menu.tap(east);
  CHECK(menu.starts == 2);
}

void nativeSurfaceRetainsInputUntilTab() {
  Menu menu;
  menu.scene.explicitFocus = true;
  CHECK(!menu.key(SDLK_DOWN) && !menu.key(SDLK_S) && !menu.key(SDLK_F2));
  CHECK(!menu.key(SDLK_RIGHT, 0, true));
  menu.tap(button(2));
  CHECK(!menu.starts && !menu.opens);
  CHECK(menu.key(SDLK_TAB) && menu.start.hasKeyboardFocus());
  CHECK(menu.key(SDLK_DOWN, 0, true) && menu.start.hasKeyboardFocus());
  menu.tap(button(0));
  menu.tap(button(2));
  CHECK(menu.opens == 1);
  CHECK(menu.key(SDLK_ESCAPE) && !menu.settings.hasKeyboardFocus());
  CHECK(!menu.key(SDLK_S) && !menu.starts);
}

void shortcutPrecedence() {
  Menu menu;
  using S = MusicSelectInputActionKind;
  int plays = 0;
  menu.start.addNavigationExtension([&](const MusicSelectInputAction &action, View *focused) {
    if (action.kind != S::Play) return false;
    CHECK(focused == &menu.start);
    ++plays;
    return true;
  });
  menu.tap(button(2));
  CHECK(plays == 1 && !menu.starts);
  CHECK(menu.key(SDLK_S) && plays == 2 && !menu.starts);
  CHECK(menu.key(SDLK_DOWN) && menu.settings.hasKeyboardFocus());
  menu.tap(button(2));
  CHECK(menu.opens == 1 && plays == 2);
  BlockingOverlayView dialog(0, 0, 400, 200);
  auto *ok = new Button(0, 0, 120, 44);
  ok->setDefaultFocus();
  ok->setOnClickListener([&] { ++menu.notices; });
  dialog.addView(ok);
  menu.scene.views.push_back(&dialog);
  menu.navigation.attach(&menu.scene);
  menu.tap(button(2));
  CHECK(menu.notices == 1 && plays == 2);
  menu.scene.views.pop_back();
  menu.navigation.attach(&menu.scene);
  menu.scene.explicitFocus = true;
  CHECK(!menu.key(SDLK_S) && plays == 2 && !menu.starts);
}

void keyboardLossAndPlaybackRecovery() {
  for (auto key : {SDLK_ESCAPE, SDLK_RETURN, SDLK_KP_ENTER, SDLK_S}) {
    Menu menu;
    BlockingOverlayView error(0, 0, 300, 200);
    auto *back = new Button(0, 0, 200, 50);
    int returns = 0;
    auto leave = [&] { ++returns; };
    back->setOnClickListener(leave);
    back->setDefaultFocus();
    error.setOnNavigationBack(leave);
    error.addView(back);
    menu.scene.views.push_back(&error);
    SDL_Event event{};
    event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    menu.navigation.handleEvent(event);
    menu.key(key);
    event.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    menu.navigation.handleEvent(event);
    menu.context.appInBackground = true;
    menu.key(key);
    menu.context.appInBackground = false;
    menu.key(key, 0, true);
    menu.tap(button(0));
    CHECK(!returns && !menu.starts);
    CHECK(menu.key(key) && returns == 1 && !menu.starts);
    menu.tap(button(2));
    CHECK(returns == 2 && !menu.starts);
  }
}

struct Editor final : Button {
  using Button::Button;
  bool composing = true;
  bool editing = true;
  bool isEditingText() const override { return editing; }
  bool hasComposition() const override { return composing; }
  int cancellations = 0;
  bool handleEventsImpl(SDL_Event &event) override {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE && composing) {
      composing = false;
      ++cancellations;
      return false;
    }
    return true;
  }
  bool navigate(NavigationAction action, int count) override {
    if (action != A::Back) return Button::navigate(action, count);
    editing = false;
    return true;
  }
};

void editorOwnsText() {
  Menu menu;
  Editor input(0, 200, 150, 45);
  int submissions = 0, switches = 0;
  input.setOnClickListener([&] { ++submissions; });
  menu.scene.views.push_back(&input);
  menu.start.addNavigationExtension([&](A action, int index, View *) {
    if (action != A::SelectTab || index != 2) return false;
    CHECK(!input.isEditingText());
    ++switches;
    return true;
  });
  CHECK(!menu.key(SDLK_RETURN) && !menu.key(SDLK_TAB) && !menu.key(SDLK_3, SDL_KMOD_CTRL));
  CHECK(input.isEditingText());
  CHECK(menu.key(SDLK_ESCAPE) && input.cancellations == 1 &&
        !input.hasComposition() && input.isEditingText());
  CHECK(menu.key(SDLK_ESCAPE, 0, true) && input.cancellations == 1 && input.isEditingText());
  CHECK(!menu.key(SDLK_S) && !menu.key(SDLK_SPACE) && !menu.key(SDLK_DOWN));
  CHECK(!menu.key(SDLK_LEFT, 0, true));
  menu.tap(button(0));
  CHECK(menu.key(SDLK_3, SDL_KMOD_CTRL) && switches == 1);
  input.editing = true;
  CHECK(menu.key(SDLK_RETURN) && submissions == 1);
  CHECK(!menu.starts && !menu.opens);
}
} // namespace

int main() {
  keyboardAndReplayVisibility();
  controllerAndSceneChanges();
  activeProfileEditsRefreshTheAttachedMenu();
  nativeSurfaceRetainsInputUntilTab();
  shortcutPrecedence();
  keyboardLossAndPlaybackRecovery();
  editorOwnsText();
}
