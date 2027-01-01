#pragma once

#include "../input/NavigationInput.h"
#include "../view/FocusNavigation.h"

class ApplicationContext;
class Scene;

// Own the foreground input subscriptions centrally. Screens contribute their
// live view roots and can yield to an exclusive input mode.
class SceneNavigation final {
public:
  explicit SceneNavigation(ApplicationContext &context) : context_(context) {}
  ~SceneNavigation();
  void attach(Scene *scene);
  void detach(Scene *scene);
  void resetInput();
  bool handleEvent(const SDL_Event &event);
  void update();
  void refresh();

private:
  ApplicationContext &context_;
  Scene *scene_ = nullptr;
  FocusNavigation focus_;
  std::unique_ptr<NavigationInput> input_;
  std::uint64_t inputProfileRevision_ = 0;
  std::uint64_t inputSubscription_ = 0;
  std::uint64_t deviceSubscription_ = 0;
  bool windowFocused_ = true;
  bool refreshPending_ = false;

  bool enabled() const;
  std::vector<View *> roots() const;
  void syncBindings();
  void startInputListening();
  void stopInputListening();
  bool processInput();
};
