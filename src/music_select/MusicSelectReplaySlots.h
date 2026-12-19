#pragma once

#include "../replay/BeatorajaReplayPath.h"
#include "../repositories/ChartRepository.h"
#include "../repositories/ReplayRepository.h"
#include "MusicSelectTypes.h"

#include <array>
#include <filesystem>
#include <optional>
#include <span>

struct MusicSelectReplayAvailability {
  std::array<bool, 4> exists{};
  bool complete = true;
};

[[nodiscard]] MusicSelectReplayAvailability musicSelectInspectReplaySlots(
    const std::array<replay::ReplayPathIdentity, 4> &paths,
    const std::filesystem::path &profileRoot);

[[nodiscard]] std::optional<std::array<replay::ReplayPathIdentity, 4>>
musicSelectChartReplaySlotPaths(const ChartMetaRecord &record,
                                int selectedLongNoteMode);

[[nodiscard]] std::array<bool, 4> musicSelectExistingChartReplaySlots(
    const ChartMetaRecord &record, int selectedLongNoteMode,
    const std::filesystem::path &profileRoot);

[[nodiscard]] std::optional<int> musicSelectChartReplayResultId(
    std::span<const ModernReplayFileInventoryEntry> entries,
    const replay::ReplayPathIdentity &slot);

[[nodiscard]] std::optional<std::array<replay::ReplayPathIdentity, 4>>
musicSelectCourseReplaySlotPaths(const MusicSelectBar &course,
                                 int selectedLongNoteMode);

[[nodiscard]] std::array<bool, 4> musicSelectExistingCourseReplaySlots(
    const MusicSelectBar &course, int selectedLongNoteMode,
    const std::filesystem::path &profileRoot);

[[nodiscard]] std::optional<int> musicSelectCourseReplayResultId(
    std::span<const ModernReplayFileInventoryEntry> entries,
    const replay::ReplayPathIdentity &slot);
