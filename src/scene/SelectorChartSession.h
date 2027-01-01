#pragma once

#include "Scene.h"
#include "SceneManager.h"
#include "../platform/SDLMainThread.h"

// Finish this step before starting selector services or consuming a tutorial or skin request.
inline std::optional<ChartRepository::Session>
openSelectorChartSession(Scene &scene, ApplicationContext &context) {
  while (true) {
    auto session = context.chartRepository.OpenSession(&context.scoreRepository);
    if (session) return session;

    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, i18n::tr("library.tasks.back.label")},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, i18n::tr("gameplay.retry.label")},
    };
    SDL_MessageBoxData prompt{};
    prompt.flags = SDL_MESSAGEBOX_ERROR;
    prompt.title = "AsoBMaShow";
    prompt.message = i18n::tr("library.tasks.database_open_failed");
    prompt.numbuttons = 2;
    prompt.buttons = buttons;
    int choice = -1;
    if (platform::sdlMain<SDL_ShowMessageBox>(&prompt, &choice) && choice == 1) continue;

    // A newly allocated scene is still owned by changeScene() until init() returns.
    scene.defer([&context] {
      context.sceneManager->changeScene("Intro");
      return false;
    }, 0);
    return std::nullopt;
  }
}
