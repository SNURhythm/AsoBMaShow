#include "SceneNavigation.h"

#include "Scene.h"

using A = NavigationAction;

SceneNavigation::~SceneNavigation() {
  stopInputListening();
}

void SceneNavigation::attach(Scene *scene) {
  stopInputListening();
  focus_.reset();
  scene_ = scene;
  refreshPending_ = false;
  if (scene_) startInputListening();
}

void SceneNavigation::detach(Scene *scene) {
  if (scene == scene_) attach(nullptr);
}

bool SceneNavigation::enabled() const {
  return scene_ && windowFocused_ && !context_.appInBackground.load() &&
         scene_->controlNavigationEnabled();
}

std::vector<View *> SceneNavigation::roots() const {
  std::vector<View *> result;
  if (scene_) scene_->appendNavigationRoots(result);
  return result;
}

void SceneNavigation::syncBindings() {
  if (input_ && inputProfileRevision_ == context_.inputProfileRevision) return;
  const auto &settings = context_.settings;
  input_ = std::make_unique<NavigationInput>(context_.inputProfile, MusicSelectInputProcessorConfig{
      .layout = musicSelectKeyLayoutForConfig(settings.skinMusicSelectInput),
      .scrollDurationLowMillis = settings.skinMusicSelectScrollDurationLow,
      .scrollDurationHighMillis = settings.skinMusicSelectScrollDurationHigh,
      .analogTicksPerScroll = settings.skinMusicSelectAnalogTicksPerScroll});
  inputProfileRevision_ = context_.inputProfileRevision;
}

void SceneNavigation::startInputListening() {
  if (input_) return;
  syncBindings();
  auto &registry = context_.inputDeviceRegistry;
  inputSubscription_ = registry.subscribeInput([this](const input::PhysicalInputEvent &event) {
    // Keyboard events go through handleEvent with their modifiers and IME state.
    if (event.control.deviceClass != input::DeviceClass::Keyboard && enabled()) {
      syncBindings();
      input_->consumeController(event);
    }
  });
  deviceSubscription_ = registry.subscribeDevices([this](const input::InputDeviceSnapshot &device) {
    if (!device.connected) input_->disconnectDevice(device.stableId);
  });
}

void SceneNavigation::stopInputListening() {
  auto &registry = context_.inputDeviceRegistry;
  if (inputSubscription_) registry.unsubscribe(std::exchange(inputSubscription_, 0));
  if (deviceSubscription_) registry.unsubscribe(std::exchange(deviceSubscription_, 0));
  input_.reset();
}

void SceneNavigation::resetInput() {
  if (input_) input_->reset();
}

bool SceneNavigation::handleEvent(const SDL_Event &event) {
  switch (event.type) {
  case SDL_EVENT_WINDOW_FOCUS_GAINED:
  case SDL_EVENT_WINDOW_FOCUS_LOST:
    windowFocused_ = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
    resetInput();
    return false;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_MOUSE_WHEEL:
    focus_.reset();
    resetInput();
    return false;
  case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
  case SDL_EVENT_GAMEPAD_BUTTON_UP:
    // The registry already translated this SDL event, including remaps.
    return enabled() && processInput();
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
    break;
  default: return false;
  }
  if (!enabled() || !input_) return false;
  if (event.type == SDL_EVENT_KEY_DOWN) {
    const auto controls = roots();
    if (auto *editor = FocusNavigation::editingControl(controls)) {
      resetInput();
      if (editor->hasComposition()) {
        if (event.key.key != SDLK_ESCAPE) return false;
        // Scene shortcuts may close the entire search or leave the page.
        // Give the first Escape exclusively to the composing text field.
        if (!event.key.repeat) {
          auto cancel = event;
          (void)editor->handleEvents(cancel);
        }
        return true;
      }
      switch (event.key.key) {
      case SDLK_TAB:
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
      case SDLK_ESCAPE:
        if (event.key.repeat) return true;
        break;
      default:
        if (!(event.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) ||
            event.key.key < SDLK_1 || event.key.key > SDLK_5) return false;
        break;
      }
    }
    if (NavigationInput::arrowDirection(event.key.key) != A::None) {
      // Native surfaces keep their own arrows until Tab enters the controls.
      if (scene_->requiresExplicitControlFocus() && !focus_.active() &&
          !FocusNavigation::activeScope(controls)) return false;
      // Swallow native repeats so they cannot also reach a scene's key handler.
      if (event.key.repeat) return true;
    }
  }
  syncBindings();
  input_->consumeKey(event.key);
  return processInput();
}

bool SceneNavigation::processInput() {
  if (!input_) return false;
  syncBindings();
  const auto frame = input_->takeFrame(SDL_GetTicks());
  if (!frame.rows && frame.command == A::None && frame.shortcuts.empty()) return false;
  // A discrete command is targeted at the currently visible control. A last
  // wheel sample in the same frame must not silently change its destination.
  auto action = frame.command == A::None && frame.rows ? A::Steps : frame.command;
  const int count = action == A::Steps ? frame.rows : frame.argument;
  auto controls = roots();
  if (action == A::CycleTab || action == A::SelectTab) {
    if (auto *editor = FocusNavigation::editingControl(controls)) {
      if (editor->hasComposition()) return false;
      // Commit through the same end-edit path as clicking another control.
      // The callback can rebuild the page or replace the foreground scene.
      auto *owner = scene_;
      editor->navigate(A::Back, 1);
      if (owner != scene_ || !enabled()) return true;
      controls = roots();
    }
  }
  if (scene_->requiresExplicitControlFocus() && !FocusNavigation::activeScope(controls) &&
      !FocusNavigation::editingControl(controls)) {
    if (!focus_.active()) {
      if (action == A::SwitchPane) action = A::Next;
      if (action != A::Next && action != A::Previous) return false;
    } else if (action == A::Back || action == A::SwitchPane) {
      focus_.reset();
      resetInput();
      return true;
    }
  }
  bool handled = false;
  for (const auto &shortcut : frame.shortcuts) {
    auto *owner = scene_;
    if (!focus_.handleShortcut(controls, shortcut)) continue;
    handled = true;
    if (owner != scene_ || !enabled()) return true;
    // A chord can open a panel, change a setting and close it in a single
    // input pump. Each edge must see the new scope and its live controls.
    controls = roots();
    focus_.refresh(controls);
  }
  if (handled && action != A::Next && action != A::Previous) return true;
  if (action == A::None || !focus_.handle(controls, action, count)) return handled;
  refreshPending_ = true;
  return true;
}

void SceneNavigation::refresh() {
  if (!std::exchange(refreshPending_, false) && !focus_.needsRefresh()) return;
  if (!enabled()) return;
  focus_.refresh(roots());
}

void SceneNavigation::update() {
  if (!enabled()) {
    resetInput();
    focus_.reset();
    return;
  }
  if (processInput()) {
    View::dispatchDeferredEventCallbacks();
    refresh();
  }
}
