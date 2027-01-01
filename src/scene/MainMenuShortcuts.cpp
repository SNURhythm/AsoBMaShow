#include "MainMenuScene.h"

#include "../ArchiveFile.h"
#include "../LongNoteModeUtils.h"
#include "../music_select/MusicSelectBarManager.h"
#include "../music_select/MusicSelectExternalActions.h"
#include "../music_select/MusicSelectInputProcessor.h"
#include "../music_select/MusicSelectReplaySlots.h"
#include "../platform/SDLMainThread.h"

#include <algorithm>
#include <array>

// Built-in library equivalents of the skinned selector's commands. The
// caller checks the live row before dispatching any chart-specific command.
bool MainMenuScene::selectorCommand(const MusicSelectInputAction &action, View *focused) {
  using A = MusicSelectInputActionKind;
  if (action.kind == A::SetPanel) {
    if (!playOptionsModal) return false;
    if (action.value) refreshPlayOptionsPanel();
    return playOptionsModal->handleShortcut(action);
  }
  if (action.kind == A::OpenSettings) {
    if (auto *settings = rootLayout->findViewByName("mainMenuSettings"))
      settings->navigate(NavigationAction::Confirm, 1);
    return true;
  }
  if (action.kind == A::Event) {
    switch (action.value) {
    case 11: {
      // Follow the common subset of beatoraja's mode order. The built-in
      // filter represents exact key modes and has no SINGLE/DOUBLE groups.
      constexpr std::array modes{7, 14, 9, 5, 10, 24, 48};
      const auto current = std::ranges::find(modes, chartRecordFilters.keyMode.value_or(0));
      if (current == modes.end()) setChartKeyModeFilter(modes.front());
      else if (current + 1 == modes.end()) setChartKeyModeFilter(std::nullopt);
      else setChartKeyModeFilter(*(current + 1));
      return true;
    }
    case 12: {
      using Sort = ChartRecordSortCriterion;
      constexpr std::array sorts{Sort::Title, Sort::MainBpm, Sort::Difficulty,
                                 Sort::ClearMark, Sort::Rate};
      const auto current = std::ranges::find(sorts, chartRecordFilters.sort.criterion);
      auto next = current == sorts.end() || current + 1 == sorts.end() ? sorts.begin() : current + 1;
      if (*next == Sort::Difficulty && !chartDifficultyRangeEnabled() && !temporaryChartFolder)
        ++next;
      setChartSortCriterion(*next);
      return true;
    }
    case 308: {
      const int mode = long_note_mode::valueFromId(profileSelections.longNoteMode);
      setLongNoteModeSelection(long_note_mode::kPlayableIds[mode % long_note_mode::kPlayableIds.size()]);
      return true;
    }
    case 211: {
      if (!context.chartLibraryTasks) return true;
      if (focused == folderRecyclerView) {
        const int index = browseFolderIndex();
        if (index < 0) return true;
        const auto &folder = folderRecyclerView->get(index);
        if (folder.type != LibraryFolderItem::Type::DifficultyTable) return true;
        const auto table = std::ranges::find(folderMetadataCache.tables, folder.tableId, &DifficultyTableInfo::id);
        if (table != folderMetadataCache.tables.end() && !table->sourceUrl.empty())
          context.chartLibraryTasks->enqueue({
              .kind = chart_library_tasks::TaskKind::UpdateDifficultyTable,
              .title = i18n::message("music_select.update_difficulty_table.label"),
              .tableId = table->id});
      } else if (selectedChartRecord) {
        const auto path = musicSelectRefreshPath({.chart = selectedChartRecord}, archive_file::splitVirtualPath);
        if (path) context.chartLibraryTasks->enqueue({
            .kind = chart_library_tasks::TaskKind::RefreshPath,
            .title = i18n::message("music_select.update_folder.label"),
            .refreshPath = *path});
      }
      return true;
    }
    case 17: openSelectedReadme(); return true;
    case 90:
      if (auto record = selectedRecordSnapshot())
        toggleChartFavorite(*record, !record->favorite);
      return true;
    case 210: openRankingsForSelection(); return true;
    case 212: revealSelectedChartInFileManager(); return true;
    default: return false;
    }
  }
  if (action.kind == A::CommandSameFolder) {
    showSelectedChartFolder();
    return true;
  }
  if (action.kind == A::CommandNextReplay) {
    if (selectedChartRecord) selectReplaySlot(*selectedChartRecord, true);
    return true;
  }
  if (action.kind == A::CopyMd5 || action.kind == A::CopySha256) {
    if (!selectedChartRecord) return true;
    const auto &meta = selectedChartRecord->meta;
    const auto &hash = action.kind == A::CopyMd5 ? meta.MD5 : meta.SHA256;
    if (!hash.empty() && !platform::sdlMain<SDL_SetClipboardText>(hash.c_str()))
      SDL_Log("Unable to copy selected chart hash: %s", SDL_GetError());
    return true;
  }
  return false;
}

bool MainMenuScene::selectReplaySlot(const ChartMetaRecord &record, bool advance) {
  // Resolve on demand. Scrolling a library must not enumerate replay files.
  const auto root = context.replayRepository.GetResolvedProfileRoot();
  const int mode = long_note_mode::valueFromId(profileSelections.longNoteMode);
  MusicSelectBar bar{.selectable = true};
  if (record.courseStart) {
    bar.courseConstraintJson = activeFolder.courseConstraintJson;
    bar.courseCharts = courseValidationForActiveFolder().records;
  }
  const auto paths = record.courseStart ? musicSelectCourseReplaySlotPaths(bar, mode)
                                        : musicSelectChartReplaySlotPaths(record, mode);
  int slot = -1;
  bool complete = true;
  if (paths) {
    const auto availability = musicSelectInspectReplaySlots(*paths, root);
    bar.replayExists = availability.exists;
    complete = availability.complete;
    for (std::size_t i = 0; i < paths->size(); ++i) {
      if (bar.replayExists[i] && selectedReplaySlot_ == (*paths)[i]) slot = static_cast<int>(i);
    }
    if (slot < 0) slot = musicSelectFirstExistingReplay(&bar);
    if (advance && slot >= 0) slot = musicSelectNextExistingReplay(&bar, slot);
  }
  selectedReplaySlot_.reset();
  if (slot >= 0) selectedReplaySlot_ = (*paths)[slot];
  if (replayButtonText) {
    if (slot >= 0) replayButtonText->setText(std::string(i18n::tr("menu.records.label")) +
                                            " · " + std::to_string(slot + 1));
    else replayButtonText->setLocalizedText(i18n::message("menu.records.label"));
  }
  return complete;
}

bool MainMenuScene::playSelectedReplay(const ChartMetaRecord &record) {
  if (willStart.load() || archiveUnzipInProgress() || pendingSelectChartPath ||
      context.chartLibraryListReloadRequested.load() ||
      context.chartLibraryFoldersReloadRequested.load()) return true;
  // Match the selector's Play fallback only when there is no replay. A
  // failed lookup of an existing replay must never start a scored attempt.
  const bool complete = selectReplaySlot(record, false);
  if (!selectedReplaySlot_) {
    if (!complete) openReplayRecordsForSelection();
    return !complete;
  }
  const auto inventory =
      context.replayRepository.FindModernReplayFileReference(*selectedReplaySlot_);
  if (inventory.status == ModernReplayFileInventoryStatus::Loaded) {
    if (record.courseStart) {
      if (auto id = musicSelectCourseReplayResultId(inventory.entries, *selectedReplaySlot_)) {
        auto stored = context.replayRepository.LoadModernCourseResult(*id);
        if (stored.status == ModernCourseResultReadStatus::Loaded && stored.record) {
          startModernCourseReplayPlayback(record, std::move(*stored.record));
          return true;
        }
      }
    } else if (auto id = musicSelectChartReplayResultId(inventory.entries, *selectedReplaySlot_)) {
      auto stored = context.replayRepository.LoadModernChartResult(*id);
      if (stored.status == ModernChartResultReadStatus::Loaded && stored.record) {
        startModernReplayPlayback(record, std::move(*stored.record));
        return true;
      }
    }
  }
  openReplayRecordsForSelection();
  return true;
}
