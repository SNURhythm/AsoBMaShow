#pragma once

#include "Scene.h"

class Button;
class View;
class TextView;
class PublicApologyModal;

class IntroScene final : public Scene {
public:
  bool needsContinuousPresentation() const override { return false; }
  bool usesResponsiveMenuCanvas() const override { return true; }
  explicit IntroScene(ApplicationContext &context)
      : Scene(context) {}
  ~IntroScene() override;

  void init() override;
  void update(float) override;
  void renderScene() override;
  void cleanupScene() override;
  EventHandleResult handleEvents(SDL_Event &) override;

private:
  void start();
  void startTutorial();
  void openSettings();
  void openPublicApology();
  void buildView();
  void layoutView();

  View *rootLayout_ = nullptr;
  View *content_ = nullptr;
  View *menu_ = nullptr;
  TextView *title_ = nullptr;
  Button *startButton_ = nullptr;
  Button *settingsButton_ = nullptr;
  Button *tutorialButton_ = nullptr;
  Button *apologyButton_ = nullptr;
  PublicApologyModal *apologyModal_ = nullptr;
  int layoutWidth_ = -1;
  int layoutHeight_ = -1;
  int lastSafeTop = -1;
  int lastSafeLeft = -1;
  int lastSafeBottom = -1;
  int lastSafeRight = -1;
  bool pendingStart_ = false;
};
