#include "input/InputCaptureController.h"
#include "input/InputProfileStore.h"
#include "input/MidiMessageParser.h"
#include "input/RealtimePhysicalInputRouter.h"
#include "scene/SettingsSceneInputActions.h"
#include "scene/SettingsSceneInputLayout.h"
#include "input/NavigationInput.h"
#include <SDL3/SDL_gamepad.h>
#include <iostream>
#include <stdexcept>

using namespace input;

struct Backend final : IInputBackend {
  explicit Backend(InputBackendSink sink) : IInputBackend(std::move(sink)) {}
  bool start(std::string &) override { return true; }
  void stop() override {}
  void pump() override {}
  using IInputBackend::publishInput;
};

struct Fixture {
  Backend *backend = nullptr;
  InputDeviceRegistry registry{std::vector<InputDeviceRegistry::BackendFactory>{
      [this](InputBackendSink sink) {
        auto device = std::make_unique<Backend>(std::move(sink));
        backend = device.get();
        return device;
      }}};
  InputProfile profile;
  InputCaptureController editor{registry, profile, [](auto &next, auto &error) {
    return InputProfileStore::saveAtomic("input.json", next, error);
  }};
  void sample(const PhysicalInputEvent &event) {
    backend->publishInput(event);
    registry.pump();
    if (!editor.lastError().empty()) throw std::runtime_error(std::string(editor.lastError()));
  }
  void play(int mode, const PhysicalInputEvent &event) {
    auto loaded = InputProfileStore::load("input.json");
    if (loaded.status != InputProfileLoadStatus::Loaded) throw std::runtime_error("load failed");
    std::cout << " saved=" << loaded.profile.bindings.size() << " press lanes=";
    RealtimePhysicalInputRouter router(loaded.profile, makeGameplayInputScopes(mode), [](auto &edge) {
      if (edge.type == RealtimePhysicalInputTransitionType::Press)
        std::cout << edge.lane << ',';
      return true;
    });
    router.setGameplayEnabled(true, 100);
    router.consume(event, 200);
    std::cout << '\n';
  }
};

int main() {
  PhysicalInputEvent pad{{"pad", DeviceClass::GameController, ControlKind::Button, 1}, 1, 1};
  for (int mode : {7, 14}) {
    Fixture f;
    auto scope = settings_scene::inputScopeForSelection(2, mode);
    auto row = settings_scene::inputActionsForScope(scope, {}).front();
    f.editor.begin(scope, row.action);
    f.sample(pad);
    std::cout << "2P mode=" << mode << " bindable=" << row.bindable;
    f.play(mode, pad);
  }
  {
    Fixture f;
    PhysicalInputEvent axis{{"stick", DeviceClass::Joystick, ControlKind::Axis}, 1, 1};
    f.editor.begin({1, 7}, {LogicalActionKind::Lane, 0});
    f.sample(axis);
    f.editor.toggleBindingInversion(f.profile.bindings.at(0).id);
    f.editor.begin({1, 7}, {LogicalActionKind::Lane, 1});
    axis.rawValue = axis.normalizedValue = -1;
    f.sample(axis);
    std::cout << "inverted + then - conflicts=" << f.editor.pendingConflicts().size();
    f.play(7, axis);
    axis.rawValue = axis.normalizedValue = 1;
    f.editor.begin({1, 7}, {LogicalActionKind::Lane, 2});
    f.sample(axis);
    std::cout << "unused + conflicts=" << f.editor.pendingConflicts().size();
    f.play(7, axis);
  }
  {
    Fixture f;
    MidiMessageParser parser;
    auto note = [&](std::uint8_t velocity) {
      return parser.consume("midi", std::array<std::uint8_t, 3>{0x90, 60, velocity}, 200).at(0);
    };
    f.editor.begin({1, 7}, {LogicalActionKind::Lane, 0});
    f.sample(note(100));
    auto capabilities = settings_scene::inputBindingEditorCapabilities(ControlKind::MidiNote);
    for (float threshold : {0.11F, 0.05F}) {
      f.editor.updateBinding(f.profile.bindings.at(0).id, {.activationThreshold = threshold});
      auto &binding = f.profile.bindings.at(0);
      std::cout << "midi requested=" << threshold << " activation=" << binding.activationThreshold
                << " release=" << binding.releaseThreshold << " releaseEditable=" << capabilities.releaseThreshold
                << " error=" << f.editor.lastError() << " velocity=15";
      f.play(7, note(15));
    }
  }
  {
    Fixture f;
    pad.control.index = SDL_GAMEPAD_BUTTON_EAST;
    NavigationInput current(f.profile, {});
    f.editor.begin({1, 7}, {LogicalActionKind::Start});
    f.sample(pad);
    current.reset();
    NavigationInput refreshed(f.profile, {});
    for (auto *reader : {&current, &refreshed}) {
      reader->consumeController(pad);
      auto command = reader->takeFrame(200).command;
      std::cout << (reader == &current ? "same scene" : "new scene")
                << " back=" << (command == NavigationAction::Back)
                << " confirm=" << (command == NavigationAction::Confirm) << '\n';
    }
  }
}
