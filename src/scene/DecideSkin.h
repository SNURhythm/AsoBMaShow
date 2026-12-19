#pragma once

#include <functional>
#include <memory>
#include <span>

class ApplicationContext;
class Scene;
struct CoursePlaySession;
struct ChartMetaRecord;
namespace result_persistence { struct ModernCourseResult; }
struct StartOptions;
class DecideLoadingOverlay;
namespace bms_parser { class Chart; class ChartMeta; }

// beforeShow runs once, before the new skin can start its own audio.
// Returns false only when the built-in display should be used.
bool showSelectedDecide(ApplicationContext &, DecideLoadingOverlay *,
                        const bms_parser::ChartMeta &, const StartOptions &,
                        const std::function<void()> &beforeShow = {});

void showCourseReplayDecide(ApplicationContext &, DecideLoadingOverlay *,
                            std::span<const ChartMetaRecord>,
                            const result_persistence::ModernCourseResult &,
                            const std::function<void()> &beforeShow = {});

// Transfer the prepared launch to the active overlay, or play immediately
// when no custom skin is running.
void startPreparedGameplay(ApplicationContext &, DecideLoadingOverlay *,
                           std::unique_ptr<bms_parser::Chart>, StartOptions);
void startPreparedGameplay(ApplicationContext &, DecideLoadingOverlay *,
                           bms_parser::Chart *, StartOptions);

// Folder autoplay reuses the retained selector and its loading worker.
bool resumeDirectoryDecide(ApplicationContext &, Scene *selector,
                           std::shared_ptr<CoursePlaySession>, bool reminderSkipped);
