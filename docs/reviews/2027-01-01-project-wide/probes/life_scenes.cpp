// Generate the included fixture with tests/scene_language_lifecycle_extract.py.
// The callbacks, gameplay scheduling flag and return targets are synthetic.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreturn-type"
#define main existing_scene_fixture_main
#include "scene_language_lifecycle_tests.cpp"
#undef main
#pragma clang diagnostic pop
#include <cstdio>

struct ActiveGame : Scene {
  using Scene::Scene;
  void init() override {}
  void update(float) override {}
  void renderScene() override {}
  void cleanupScene() override {}
  bool pausesBackgroundTasksForPerformance() const override { return true; }
};

static void reopen(bool consume) {
  ApplicationContext context;
  SceneManager manager(context);
  manager.changeScene(std::make_unique<ObservedScene>(context));
  Scene *owner = manager.currentScene;
  int opens = 0;
  owner->defer([&] {
    ++opens;
    manager.changeScene(std::make_unique<ObservedScene>(context), true);
    return consume;
  }, 0, true);
  ++context.currentFrame;
  manager.handleDeferred();
  manager.changeScene(owner);
  ++context.currentFrame;
  manager.handleDeferred();
  std::printf("consume=%d opens=%d ownerActive=%d\n", consume, opens, manager.currentScene == owner);
}

static void launch(bool queueAgain, bool queueListen) {
  ApplicationContext context;
  SceneManager manager(context);
  manager.changeScene(std::make_unique<ObservedScene>(context));
  auto *viewer = manager.currentScene;
  int starts = 0;
  bool listenWhilePaused = false;
  auto start = [&] {
    ++starts;
    manager.changeScene(std::make_unique<ActiveGame>(context), true);
    return true;
  };
  viewer->defer(start, 0, true);
  if (queueAgain) viewer->defer(start, 0, true);
  if (queueListen) viewer->defer([&] {
    listenWhilePaused = manager.currentScene != viewer;
    return true;
  }, 0, true);
  ++context.currentFrame;
  manager.handleDeferred();
  manager.changeScene(viewer);
  std::string error;
  const bool allowed = manager.canPrepareForStorageMaintenance(error);
  std::printf("starts=%d listenWhilePaused=%d viewerActive=%d retained=%zu storageAllowed=%d\n",
              starts, listenWhilePaused, manager.currentScene == viewer,
              manager.backgroundScenes.size(), allowed);
}

static void failedCourseRestart(bool respectOwner) {
  ApplicationContext context;
  SceneManager manager(context);
  manager.registerScene("MainMenu", std::make_unique<ObservedScene>(context));
  manager.changeScene(std::make_unique<ObservedScene>(context));
  auto *selector = manager.currentScene;
  manager.changeScene(std::make_unique<ActiveGame>(context), true);
  if (respectOwner) manager.changeScene(selector, false);
  else manager.changeScene("MainMenu");
  std::printf("respectOwner=%d selectorActive=%d retained=%zu\n", respectOwner,
              manager.currentScene == selector, manager.backgroundScenes.size());
}

int main() {
  failedCourseRestart(false);
  failedCourseRestart(true);
  reopen(false);
  reopen(true);
  launch(false, false);
  launch(true, false);
  launch(false, true);
}
