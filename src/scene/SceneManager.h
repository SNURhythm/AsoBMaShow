#pragma once

#include <SDL3/SDL.h>
#include "../settings/PresentationOrientation.h"
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <utility>
class Scene;
class SceneNavigation;
class EventHandleResult;
class ApplicationContext;
class SceneManager {
private:
  ApplicationContext &context;
  std::unique_ptr<SceneNavigation> navigation_;
  bool isRegisteredScene(const Scene *scene) const;
  void cleanupSceneInstance(Scene *scene);
  void updateForegroundSceneState();
  bool resumingScene_ = false;
  bool orientationLocked_ = false;
  std::optional<std::pair<std::string, bool>> pendingRegisteredSceneChange_;

public:
  Scene* currentScene = nullptr;
  std::unordered_set<Scene*> backgroundScenes;
  std::unordered_map<std::string, std::unique_ptr<Scene>> registeredScenes;
  
  SceneManager() = delete;
  ~SceneManager();
  explicit SceneManager(ApplicationContext &context);
  SceneManager(const SceneManager &) = delete;
  SceneManager &operator=(const SceneManager &) = delete;
  SceneManager(SceneManager &&) = delete;
  SceneManager &operator=(SceneManager &&) = delete;
  
  // Scene registration
  void registerScene(const std::string& name, std::unique_ptr<Scene> scene);
  [[nodiscard]] bool hasRegisteredScene(const std::string &name) const;
  [[nodiscard]] bool hasBackgroundScene(const Scene *scene) const;
  
  // Scene changing
  void changeScene(std::unique_ptr<Scene> newScene,
                   bool keepBackground = false);
  void changeScene(Scene *newScene, bool keepBackground = false);
  void changeScene(const std::string& sceneName, bool keepBackground = false);
  
  void setPresentationOrientation(player_settings::PresentationOrientation);
  EventHandleResult handleEvents(SDL_Event &event);
  void resetNavigationInput();
  bool canPrepareForStorageMaintenance(std::string &error);
  bool prepareForStorageMaintenance(std::string &error);
  void cleanup();
  void update(float dt);
  void handleDeferred();
  void render();
};
