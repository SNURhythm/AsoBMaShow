#include "MainMenuScene.h"

#include "DecideLoadingOverlay.h"
#include "MainMenuBrowseInput.h"
#include "NewcomerTutorialView.h"
#include "../view/Button.h"
#include "../view/LibraryFolderItemView.h"

#include <algorithm>
#include <utility>

bool MainMenuScene::shellModalOpen() const {
  return (playOptionsModalRoot && playOptionsModalRoot->getVisible()) ||
         (parseLogModalRoot && parseLogModalRoot->getVisible()) ||
         (musicModalRoot && musicModalRoot->getVisible()) ||
         (tasksModalRoot && tasksModalRoot->getVisible()) ||
#if TARGET_OS_ANDROID
         (fileActionsModalRoot_ && fileActionsModalRoot_->getVisible()) ||
#endif
         (rankingsModal && rankingsModal->isOpen());
}

bool MainMenuScene::browseInputBlocked() const {
  return !rootLayout || !selectorTabActive() || pendingTab_ || willStart.load() ||
         !browseWindowFocused_ || context.appInBackground.load() ||
         context.storageMaintenanceActive || shellModalOpen() ||
         (tutorial_ && tutorial_->getVisible()) ||
         (decideOverlay_ && decideOverlay_->getVisible()) ||
         (archiveUnzipModal_ && archiveUnzipModal_->isVisible()) ||
         (tasksDialog_ && tasksDialog_->isVisible()) ||
         (readmeModal_ && readmeModal_->isVisible()) ||
         (findBmsModal_ && findBmsModal_->isVisible()) ||
         (recordsModal_ && recordsModal_->isVisible()) ||
         (selectorContextMenu_ && selectorContextMenu_->isOpen()) ||
         (revealContextMenu && revealContextMenu->isOpen());
}

bool MainMenuScene::browseDropdownOpen() const {
  return chartKeyModeDropdownOpen || chartClearMarkDropdownOpen ||
         chartScoreRankDropdownOpen || chartDifficultyMinDropdownOpen ||
         chartDifficultyMaxDropdownOpen;
}

TextInputBox *MainMenuScene::browseEditor() const {
  return searchBox->getSelected() ? searchBox : chartFilterPanel->focusedInput();
}

void MainMenuScene::startBrowseInput() {
  if (browseInput_ || !rootLayout) return;
  browseWindowFocused_ = true;
  browseInput_ = std::make_unique<MainMenuBrowseInput>(context.inputProfile,
      MusicSelectInputProcessorConfig{
          .layout = musicSelectKeyLayoutForConfig(context.settings.skinMusicSelectInput),
          .scrollDurationLowMillis = context.settings.skinMusicSelectScrollDurationLow,
          .scrollDurationHighMillis = context.settings.skinMusicSelectScrollDurationHigh,
          .analogTicksPerScroll = context.settings.skinMusicSelectAnalogTicksPerScroll});
  browseSubscription_ = context.inputDeviceRegistry.subscribeInput(
      [this](const input::PhysicalInputEvent &event) {
        if (event.control.deviceClass == input::DeviceClass::Keyboard) return;
        if (browseInputBlocked() || browseDropdownOpen() || browseEditor()) {
          resetBrowseInput();
          return;
        }
        browseInput_->consumeController(event);
      });
  browseDeviceSubscription_ = context.inputDeviceRegistry.subscribeDevices(
      [this](const input::InputDeviceSnapshot &device) {
        if (!device.connected) browseInput_->disconnectDevice(device.stableId);
      });
}

void MainMenuScene::stopBrowseInput() {
  if (browseSubscription_) context.inputDeviceRegistry.unsubscribe(std::exchange(browseSubscription_, 0));
  if (browseDeviceSubscription_) context.inputDeviceRegistry.unsubscribe(std::exchange(browseDeviceSubscription_, 0));
  browseInput_.reset();
}

void MainMenuScene::resetBrowseInput() {
  if (browseInput_) browseInput_->reset();
}

bool MainMenuScene::handleBrowseEvent(SDL_Event &event) {
  if (!browseInput_) return false;
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_FINGER_DOWN ||
      event.type == SDL_EVENT_MOUSE_WHEEL) {
    resetBrowseInput();
    focusFolder(-1);
    return false;
  }
  if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) return false;
  if (browseInputBlocked()) {
    resetBrowseInput();
    return false;
  }
  const bool press = event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat;
  if (auto *editor = browseEditor()) {
    resetBrowseInput();
    const bool submit = event.key.key == SDLK_RETURN || event.key.key == SDLK_KP_ENTER ||
                        event.key.key == SDLK_TAB;
    if (press && !editor->hasComposition() && (submit || event.key.key == SDLK_ESCAPE)) {
      editor->endEditing();
      updateSearchFocus();
      if (submit && editor == searchBox) focusSongs(true);
      return true;
    }
    return false;
  }
  if (press && event.key.key == SDLK_ESCAPE) {
    if (chartFilterPanelVisible || chartSortPanelVisible) {
      chartSortPanelVisible = false;
      setChartFilterPanelVisible(false);
      return true;
    }
    if (browseFolderKey_.empty() && !searchText.empty()) {
      clearSearch();
      return true;
    }
  }
  if (browseDropdownOpen()) {
    resetBrowseInput();
    return false;
  }
  browseInput_->consumeKey(event.key);
  processBrowseInput();
  return true;
}

int MainMenuScene::browseFolderIndex() const {
  if (browseFolderKey_.empty()) return -1;
  const auto &items = folderRecyclerView->getItems();
  const auto it = std::ranges::find(items, browseFolderKey_, &LibraryFolderItem::key);
  return it == items.end() ? -1 : static_cast<int>(it - items.begin());
}

void MainMenuScene::focusFolder(int index) {
  if (index < 0 && browseFolderKey_.empty()) return;
  const auto mark = [this](int row, bool focused) {
    if (auto *view = dynamic_cast<LibraryFolderItemView *>(folderRecyclerView->getViewByIndex(row)))
      view->setBrowseFocus(focused);
  };
  mark(browseFolderIndex(), false);
  browseFolderKey_.clear();
  if (index < 0 || index >= folderRecyclerView->size()) return;
  browseFolderKey_ = folderRecyclerView->get(index).key;
  setLibraryDrawerOpen(true);
  folderRecyclerView->revealIndex(index);
  mark(index, true);
}

void MainMenuScene::clearSearch() {
  searchText.clear();
  searchBox->setEditingText({});
  if (auto *hint = rootLayout->findViewByName("mainMenuSearchHint")) hint->setVisible(true);
  reloadChartList();
}

void MainMenuScene::focusSongs(bool searchSubmitted) {
  focusFolder(-1);
  setLibraryDrawerOpen(false);
  if (recyclerView->size() == 0) return;
  // Search results may start with random entries or the course-start action.
  int index = recyclerView->selectedIndex;
  if (searchSubmitted && !searchText.empty() && chartListCache.leadingCount() < recyclerView->size())
    index = chartListCache.leadingCount();
  recyclerView->browseTo(index >= 0 && index < recyclerView->size() ? index : 0);
}

void MainMenuScene::browseFolder(int index, bool back) {
  // Opening a branch replaces the sidebar's storage. Keep a copy across it.
  const auto folder = folderRecyclerView->get(index);
  const bool expand = !back && !folder.expanded;
  const bool collapse = back && folder.expanded;
  if (folder.expandable && (expand || collapse)) {
    selectFolder(folder);
    const int current = browseFolderIndex();
    if (current < 0) return;
    focusFolder(current);
    if (back || (current + 1 < folderRecyclerView->size() &&
                 folderRecyclerView->get(current + 1).depth > folder.depth)) return;
  } else if (back) {
    for (int parent = index - 1; parent >= 0; --parent) {
      const auto &candidate = folderRecyclerView->get(parent);
      if (!candidate.sectionHeader && candidate.depth < folder.depth) {
        focusFolder(parent);
        return;
      }
    }
  } else if (temporaryChartFolder || activeFolder.key != folder.key) {
    folderRecyclerView->selectedIndex = index;
    selectFolder(folder, false);
    folderRecyclerView->rebindVisibleItems();
  }
  focusSongs();
}

void MainMenuScene::processBrowseInput() {
  if (!browseInput_) return;
  if (browseInputBlocked() || browseDropdownOpen() || browseEditor()) {
    resetBrowseInput();
    return;
  }
  using Command = MainMenuBrowseInput::Command;
  const auto frame = browseInput_->takeFrame(SDL_GetTicks());
  if (!frame.rows && frame.command == Command::None) return;
  if (frame.command == Command::SwitchTab) {
    selectTab(activeTab_ == Tab::Play ? Tab::Course : Tab::Play);
    return;
  }
  if (frame.command == Command::Search) {
    resetBrowseInput();
    focusFolder(-1);
    setLibraryDrawerOpen(false);
    searchBox->beginEditing();
    updateSearchFocus();
    return;
  }

  int folder = browseFolderIndex();
  if (folder < 0 && !browseFolderKey_.empty()) {
    // A background refresh removed the focused folder. Restore a visible
    // cursor and consume this input so it cannot start a song instead.
    focusFolder(folderRecyclerView->selectedIndex);
    return;
  }
  const auto target = [&](const auto &list, int index) {
    const int count = list.size();
    if (!count) return -1;
    if (frame.command == Command::First) return list.nextSelectableIndex(-1, 1);
    if (frame.command == Command::Last) return list.nextSelectableIndex(-1, -1);
    if (frame.command == Command::PageUp || frame.command == Command::PageDown) {
      const int page = std::max(1, list.getContentHeight() / list.itemHeight);
      const int direction = frame.command == Command::PageUp ? -1 : 1;
      const int row = std::clamp(std::max(index, 0) + direction * page, 0, count - 1);
      return list.nextSelectableIndex(row - direction, direction);
    }
    const int direction = frame.rows < 0 ? -1 : 1;
    for (int step = 0; step < std::abs(frame.rows); ++step)
      index = list.nextSelectableIndex(index, direction);
    return index;
  };
  if (frame.rows || frame.command == Command::First || frame.command == Command::Last ||
      frame.command == Command::PageUp || frame.command == Command::PageDown) {
    if (folder >= 0) {
      folder = target(*folderRecyclerView, folder);
      focusFolder(folder);
    } else {
      setLibraryDrawerOpen(false);
      recyclerView->browseTo(target(*recyclerView, recyclerView->selectedIndex));
    }
  }

  if (frame.command == Command::SwitchPane && folder >= 0) {
    focusSongs();
  } else if (frame.command == Command::SwitchPane || (frame.command == Command::Back && folder < 0)) {
    const int active = folderRecyclerView->selectedIndex;
    focusFolder(active >= 0 ? active : folderRecyclerView->nextSelectableIndex(-1, 1));
  } else if (frame.command == Command::Confirm || frame.command == Command::Back) {
    if (folder >= 0) {
      browseFolder(folder, frame.command == Command::Back);
      return;
    }
    const int index = recyclerView->selectedIndex;
    // A filter can retain playable details after hiding their row. Never
    // launch that retained chart when the user confirms a fresh result list.
    if (index < 0 || index >= recyclerView->size()) {
      focusSongs();
      return;
    }
    const auto &row = recyclerView->get(index);
    if (!selectedChartRecord || !main_menu_library::sameChartSelection(row, *selectedChartRecord)) return;
    if (row.addRecommendedGoals || (startButton->getVisible() && startButton->isEnabled()))
      activateSelection();
  }
}

void MainMenuScene::activateSelection() {
  if (willStart.load()) return;
  const auto selectedRecord = selectedRecordSnapshot();
  if (activeFolder.type == LibraryFolderItem::Type::Course &&
      (!selectedRecord || selectedRecord->courseStart)) {
    startSelectedCourse();
    return;
  }
  startSelectedChart();
}
