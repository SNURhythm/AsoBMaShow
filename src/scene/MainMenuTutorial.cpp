#include "MainMenuScene.h"
#include "NewcomerTutorialView.h"

#include "../i18n/PlatformLocale.h"
#include "../view/Button.h"
#include "../view/ScrollView.h"

#if TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#endif

void MainMenuScene::buildTutorial() {
  NewcomerTutorialOptions options;
  {
    std::lock_guard lock(context.applicationUiStateMutex);
    options.languagePreference = context.applicationUiState.language;
  }
  options.showTables = !folderMetadataCache.tables.empty();
#if TARGET_OS_ANDROID
  options.importChoices = !AndroidBuildHasManageExternalStorage();
#endif
  const float originalScroll = tutorialRightScroll_->getScrollOffset();
  tutorial_ = new NewcomerTutorialView({
      .saveLanguage = [this](const std::string &language) {
        auto &preference = context.applicationUiState.language;
        std::string previous;
        {
          std::lock_guard lock(context.applicationUiStateMutex);
          previous = preference;
          preference = language;
        }
        if (!context.saveApplicationUiState()) {
          std::lock_guard lock(context.applicationUiStateMutex);
          preference = previous;
          return false;
        }
        i18n::initializePlatformLanguage(language);
        onLanguageChanged();
        return true;
      },
      .complete = [this] {
        auto &completed = context.applicationUiState.newcomerTutorialCompleted;
        bool previous;
        {
          std::lock_guard lock(context.applicationUiStateMutex);
          previous = completed;
          completed = true;
        }
        if (!context.saveApplicationUiState()) {
          std::lock_guard lock(context.applicationUiStateMutex);
          completed = previous;
          return false;
        }
        return true;
      },
      .target = [this](NewcomerTutorialStep step) -> View * {
        switch (step) {
        case NewcomerTutorialStep::Tables: return folderRecyclerView;
        case NewcomerTutorialStep::Folder: return addFolderButton_;
        case NewcomerTutorialStep::Download: return findBmsButton;
        case NewcomerTutorialStep::Language: return nullptr;
        case NewcomerTutorialStep::PlayOptions: break;
        }
        View *target = readyPlayOptionsButton;
        // Play options can scroll on short screens or sit in the fixed dock.
        auto *scrollContent = tutorialRightScroll_
            ? tutorialRightScroll_->getContentView() : nullptr;
        const bool targetScrolls = scrollContent &&
            scrollContent->findViewByName("mainMenuPlayOptions") == target;
        if (target && targetScrolls) {
          const int top = tutorialRightScroll_->getY();
          const int bottom = top + tutorialRightScroll_->getHeight();
          if (target->getY() < top || target->getY() + target->getHeight() > bottom) {
            tutorialRightScroll_->setScrollOffset(
                tutorialRightScroll_->getScrollOffset() + target->getY() - top);
          }
        }
        return target;
      },
      .stepChanged = [this, originalScroll](NewcomerTutorialStep step) {
        const bool active = tutorial_ && tutorial_->getVisible();
        setLibraryDrawerOpen(active && step == NewcomerTutorialStep::Tables);
        refreshPrimaryActionVisibility();
        if (!active) {
          tutorialRightScroll_->setScrollOffset(originalScroll);
        }
      },
  }, options);
  rootLayout->addView(tutorial_);
  rootLayout->applyYogaLayout();
}
