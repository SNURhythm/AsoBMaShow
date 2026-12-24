#pragma once

// Lifecycle fixtures use placeholder views and have no input registry.
struct SceneNavigation {
  explicit SceneNavigation(ApplicationContext &) {}
  void attach(Scene *) {}
  void detach(Scene *) {}
  bool handleEvent(const SDL_Event &) { return false; }
  void refresh() {}
  void update() {}
  void resetInput() {}
};
