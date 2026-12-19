#include "MainMenuScene.h"

#include "MusicPlayerScene.h"
#include "../view/Button.h"
#include "../view/LibraryFolderItemView.h"
#include "../view/NavigationExtensions.h"

#include <algorithm>

bool MainMenuScene::controlNavigationEnabled() const {
  return rootLayout && !pendingTab_ && !willStart.load() && !context.storageMaintenanceActive;
}

void MainMenuScene::appendNavigationRoots(std::vector<View *> &roots) {
  if (auto *tab = activeUtilityTab()) tab->appendNavigationRoots(roots);
  Scene::appendNavigationRoots(roots);
}

void MainMenuScene::installNavigationExtensions() {
  rootLayout->addNavigationExtension(navigation::tabSwitcher<Tab>(
      {Tab::Play, Tab::Course, Tab::Music, Tab::Ir, Tab::Kombo},
      activeTab_, [this](Tab tab) { selectTab(tab); }));
  rootLayout->addNavigationExtension([this](NavigationAction action, int, View *) {
    if (action != NavigationAction::SwitchTab) return false;
    selectTab(activeTab_ == Tab::Play ? Tab::Course : Tab::Play);
    return true;
  });
  rootLayout->addNavigationExtension([this](NavigationAction action, int count, View *focused) {
    return selectorTabActive() && navigateLibrary(action, count, focused);
  });
  recyclerView->setDefaultFocus();
  folderRecyclerView->setOnFocusChanged([this](bool focused) {
    if (!focused) focusFolder(-1);
    else if (browseFolderKey_.empty()) {
      const int active = folderRecyclerView->selectedIndex;
      focusFolder(active >= 0 ? active : folderRecyclerView->nextSelectableIndex(-1, 1));
    }
  });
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
  if (!folderRecyclerView->hasKeyboardFocus()) folderRecyclerView->requestFocus();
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
  if (!recyclerView->getVisible()) {
    // An empty-state message replaces the list. Keep the query reachable
    // and avoid a pending focus request on a hidden list.
    searchBox->requestFocus();
    return;
  }
  recyclerView->requestFocus();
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

bool MainMenuScene::navigateLibrary(NavigationAction action, int count, View *focused) {
  using A = NavigationAction;
  if (action == A::Options) {
    showPlayOptionsModal();
    return true;
  }
  if (action == A::Search) {
    focusFolder(-1);
    setLibraryDrawerOpen(false);
    searchBox->beginEditing();
    updateSearchFocus();
    return true;
  }
  if (focused && focused->isEditingText()) return false;
  if (action == A::Back && (chartFilterPanelVisible || chartSortPanelVisible)) {
    chartSortPanelVisible = false;
    setChartFilterPanelVisible(false);
    return true;
  }
  if (action == A::Back && !searchText.empty() &&
      (focused == searchBox || focused == recyclerView)) {
    clearSearch();
    if (recyclerView->getVisible()) recyclerView->requestFocus();
    return true;
  }
  const bool folders = focused == folderRecyclerView;
  if (action == A::SwitchPane || (focused == recyclerView && action == A::Left)) {
    if (folders) focusSongs();
    else {
      const int active = folderRecyclerView->selectedIndex;
      focusFolder(active >= 0 ? active : folderRecyclerView->nextSelectableIndex(-1, 1));
    }
    return true;
  }
  if (!folders && focused != recyclerView) return false;
  if (folders) {
    const int index = browseFolderIndex();
    if (index < 0) {
      // A refresh removed the focused folder. Do not activate another item.
      focusFolder(folderRecyclerView->selectedIndex);
    } else if (isRowNavigation(action)) {
      focusFolder(folderRecyclerView->navigationIndex(action, count, index));
    } else if (action == A::Confirm || action == A::Right) {
      browseFolder(index, false);
    } else if (action == A::Back || action == A::Left) {
      browseFolder(index, true);
    } else return false;
    return true;
  }
  if (action == A::Back) {
    const int active = folderRecyclerView->selectedIndex;
    focusFolder(active >= 0 ? active : folderRecyclerView->nextSelectableIndex(-1, 1));
    return true;
  }
  const int index = recyclerView->selectedIndex;
  if (isRowNavigation(action)) {
    setLibraryDrawerOpen(false);
    recyclerView->browseTo(recyclerView->navigationIndex(action, count, index));
    return true;
  }
  if (action != A::Confirm) return false;
  // A filter may retain details for a chart whose row has disappeared.
  if (index < 0 || index >= recyclerView->size()) {
    focusSongs();
    return true;
  }
  const auto &row = recyclerView->get(index);
  if (selectedChartRecord && main_menu_library::sameChartSelection(row, *selectedChartRecord) &&
      (row.addRecommendedGoals || (startButton->getVisible() && startButton->isEnabled())))
    activateSelection();
  return true;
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
