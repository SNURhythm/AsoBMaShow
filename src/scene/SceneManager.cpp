#include "SceneManager.h"
#include "Scene.h"
#include "SceneNavigation.h"
SceneManager::SceneManager(ApplicationContext &context)
    : context(context), navigation_(std::make_unique<SceneNavigation>(context)) {
  context.sceneManager = this;
}

bool SceneManager::isRegisteredScene(const Scene *scene) const {
  if (scene == nullptr) {
    return false;
  }
  for (const auto &[name, registeredScene] : registeredScenes) {
    (void)name;
    if (registeredScene.get() == scene) {
      return true;
    }
  }
  return false;
}

void SceneManager::cleanupSceneInstance(Scene *scene) {
  if (scene == nullptr) {
    return;
  }
  navigation_->detach(scene);
  scene->cleanup();
  if (!isRegisteredScene(scene)) {
    delete scene;
  }
}

void SceneManager::updateForegroundSceneState() {
  navigation_->attach(currentScene);
  ui::invalidate();
  if (context.setResponsiveMenuCanvas) {
    context.setResponsiveMenuCanvas(currentScene && currentScene->usesResponsiveMenuCanvas());
  }
  const bool lockOrientation = currentScene && currentScene->locksOrientation();
  if (lockOrientation != orientationLocked_) {
    orientationLocked_ = lockOrientation;
    if (context.setGameplayOrientationLocked) {
      context.setGameplayOrientationLocked(lockOrientation);
    }
  }
  // A new foreground scene starts a fresh pacing span even when it retains
  // the previous scene's orientation lock (for example a course stage).
  if (context.requestImprovedFramePacing) context.requestImprovedFramePacing();
  const bool shouldPause =
      currentScene != nullptr &&
      currentScene->pausesBackgroundTasksForPerformance();
  const bool changed =
      context.backgroundTasksPausedForForegroundScene.exchange(shouldPause) !=
      shouldPause;
  if (context.chartLibraryTasks) {
    context.chartLibraryTasks->setGameplayPaused(shouldPause);
  }
  if (changed && context.notifyBackgroundTaskPauseStateChanged) {
    context.notifyBackgroundTaskPauseStateChanged();
  }
}

void SceneManager::setPresentationOrientation(player_settings::PresentationOrientation orientation) {
  if (context.settings.activePresentationOrientation() == orientation) return;
  ui::invalidate();
  // Finish edits while their original owner is still selected. Retained scenes
  // keep their lists/selection; only presentation controls are refreshed.
  auto retained = backgroundScenes;
  if (currentScene) retained.insert(currentScene);
  for (auto *scene : retained) scene->onPresentationOrientationWillChange();
  context.settings.setActivePresentationOrientation(orientation);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (context.gameplaySkinLifecycle) {
    if (const auto profile = skin::makeSkinProfileId(context.profileManager.activeProfile().id))
      context.gameplaySkinLifecycle->profileChanged(*profile, orientation);
  }
#endif
  for (auto *scene : retained) scene->onPresentationOrientationChanged();
}

void SceneManager::registerScene(const std::string& name, std::unique_ptr<Scene> scene) {
  registeredScenes[name] = std::move(scene);
}

bool SceneManager::hasRegisteredScene(const std::string &name) const {
  return registeredScenes.contains(name);
}

bool SceneManager::hasBackgroundScene(const Scene *scene) const {
  return scene != nullptr && backgroundScenes.contains(const_cast<Scene *>(scene));
}

void SceneManager::changeScene(std::unique_ptr<Scene> newScene,
                               bool keepBackground) {
  if (newScene == nullptr) {
    return;
  }

  if (context.storageMaintenanceActive && newScene->pausesBackgroundTasksForPerformance()) return;
  Scene *newScenePtr = newScene.get();
  if (currentScene && !keepBackground) {
    Scene *sceneToRelease = currentScene;
    currentScene = nullptr;
    cleanupSceneInstance(sceneToRelease);
  }
  if (keepBackground && currentScene && currentScene != newScenePtr) {
    currentScene->onPause();
    backgroundScenes.insert(currentScene);
  }

  currentScene = newScenePtr;
  updateForegroundSceneState();
  try {
    currentScene->prepareForUse();
    currentScene->init();
  } catch (...) {
    if (currentScene == newScenePtr) {
      currentScene = nullptr;
      updateForegroundSceneState();
    }
    throw;
  }
  newScene.release();
}

void SceneManager::changeScene(Scene *newScene, bool keepBackground) {
  if (context.storageMaintenanceActive && newScene && newScene->pausesBackgroundTasksForPerformance()) return;
  // Check if the new scene is already in backgroundScenes (O(1) lookup)
  auto it = backgroundScenes.find(newScene);
  
  // Handle current scene (common logic)
  if (currentScene && !keepBackground) {
    Scene *sceneToRelease = currentScene;
    cleanupSceneInstance(sceneToRelease);
  }
  if (keepBackground && currentScene && currentScene != newScene) {
    currentScene->onPause();
    backgroundScenes.insert(currentScene);
  }
  
  if (it != backgroundScenes.end()) {
    // Scene is in background, bring it to foreground
    currentScene = newScene;
    backgroundScenes.erase(it);
    updateForegroundSceneState();
    pendingRegisteredSceneChange_.reset();
    resumingScene_ = true;
    try {
      currentScene->refreshLanguageIfNeeded();
      currentScene->onResume();
    } catch (...) {
      resumingScene_ = false;
      pendingRegisteredSceneChange_.reset();
      throw;
    }
    resumingScene_ = false;
    if (pendingRegisteredSceneChange_) {
      auto pending = std::exchange(pendingRegisteredSceneChange_, std::nullopt);
      changeScene(pending->first, pending->second);
    }
    // Don't call init() again since the scene is already initialized
  } else {
    // Normal scene change for new or registered scenes
    currentScene = newScene;
    updateForegroundSceneState();
    currentScene->prepareForUse();
    try {
      currentScene->init();
    } catch (...) {
      if (currentScene == newScene) {
        currentScene = nullptr;
        updateForegroundSceneState();
      }
      throw;
    }
  }
}

void SceneManager::changeScene(const std::string& sceneName, bool keepBackground) {
  if (resumingScene_) {
    pendingRegisteredSceneChange_ = {sceneName, keepBackground};
    return;
  }
  auto it = registeredScenes.find(sceneName);
  if (it != registeredScenes.end()) {
    // Use the existing changeScene method with the scene pointer
    Scene* scenePtr = it->second.get();
    changeScene(scenePtr, keepBackground);
  }
  // Note: Could add error handling here if scene name not found
}

EventHandleResult SceneManager::handleEvents(SDL_Event &event) {
  EventHandleResult result;
  View::dispatchTemporaryEventListeners(event);
  if (currentScene) {
    currentScene->refreshLanguageIfNeeded();
    if (!navigation_->handleEvent(event)) result = currentScene->handleEvents(event);
  }
  View::dispatchDeferredEventCallbacks();
  if (currentScene) {
    currentScene->refreshLanguageIfNeeded();
    navigation_->refresh();
  }
  return result;
}

void SceneManager::resetNavigationInput() { navigation_->resetInput(); }

void SceneManager::update(float dt) {
  navigation_->update();
  if (currentScene) {
    currentScene->refreshLanguageIfNeeded();
    currentScene->update(dt);
    navigation_->refresh();
  }
}

void SceneManager::handleDeferred() {
  if (currentScene) {
    currentScene->handleDeferred();
  }
}

void SceneManager::render() {
  context.gameplayBgaCompositeState = {};
  if (currentScene) {
    currentScene->render();
  }
}

bool SceneManager::canPrepareForStorageMaintenance(std::string &error) {
  auto scenes = backgroundScenes;
  if (currentScene) scenes.insert(currentScene);
  for (auto &[name, scene] : registeredScenes) if (scene) scenes.insert(scene.get());
  for (auto *scene : scenes) if (!scene->canPrepareForStorageMaintenance(error)) return false;
  return true;
}

bool SceneManager::prepareForStorageMaintenance(std::string &error) {
  if (!canPrepareForStorageMaintenance(error)) return false;
  auto scenes = backgroundScenes;
  if (currentScene) scenes.insert(currentScene);
  for (auto &[name, scene] : registeredScenes) if (scene) scenes.insert(scene.get());
  for (auto *scene : scenes) if (!scene->prepareForStorageMaintenance(error)) return false;
  return true;
}

void SceneManager::cleanup() {
  if (currentScene != nullptr) {
    cleanupSceneInstance(currentScene);
    currentScene = nullptr;
    updateForegroundSceneState();
  }

  for (auto *scene : backgroundScenes) {
    if (!isRegisteredScene(scene)) {
      cleanupSceneInstance(scene);
    }
  }
  backgroundScenes.clear();

  for (auto &[name, scene] : registeredScenes) {
    (void)name;
    scene->cleanup();
  }
  registeredScenes.clear();
  updateForegroundSceneState();
}
SceneManager::~SceneManager() { cleanup(); }
