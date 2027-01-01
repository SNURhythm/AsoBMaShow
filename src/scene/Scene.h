#pragma once
#include "../view/View.h"
#include "../i18n/Localization.h"
#include "../context.h"
#include "../ui/PresentationSchedule.h"
#include <SDL3/SDL.h>
#include <vector>
#include <set>
#include <memory>
#include <mutex>
struct EventHandleResult {
  bool quit = false;
};
class Scene {

public:
  Scene() = delete;
  Scene(ApplicationContext &context) : context(context) {}
  Scene(const Scene &) = delete;
  Scene &operator=(const Scene &) = delete;
  Scene(Scene &&) = delete;
  Scene &operator=(Scene &&) = delete;
  std::vector<View *> views;
  std::map<Uint64, std::pair<Uint64, std::vector<std::function<bool()>>>>
      deferred;
  virtual void init() = 0; // Initialize the scene
  virtual void onPresentationOrientationWillChange() {}
  virtual void onPresentationOrientationChanged() {}
  virtual void onPause() {}
  virtual void onResume() {}
  // Admission must inspect every retained scene before any owner releases media.
  virtual bool canPrepareForStorageMaintenance(std::string &error) {
    if (!pausesBackgroundTasksForPerformance()) return true;
    error = "Finish the active gameplay or export first.";
    return false;
  }
  virtual bool prepareForStorageMaintenance(std::string &error) {
    return canPrepareForStorageMaintenance(error);
  }
  virtual void onLanguageChanged() {
    for (auto *view : views) {
      view->propagateLanguageChange();
    }
  }
  void refreshLanguageIfNeeded() {
    const auto currentRevision = i18n::revision();
    if (languageRevision_ != currentRevision) {
      languageRevision_ = currentRevision;
      ui::invalidate();
      onLanguageChanged();
    }
  }
  virtual void onApplicationBackgroundChanged(bool) {}
  virtual void onMemoryPressure() {}
  // Input history was lost; retire held controls without changing playback.
  virtual void onInputQueueOverflow() {
    for (auto *view : views) view->cancelPointerInput();
  }
  virtual bool continuesAudioInBackground() const { return false; }
  // CPU-only work: no rendering, resource preparation, or scene transitions.
  virtual void updateWhileBackgrounded() {}
  // Progress only: no scene transitions or event dispatch during owner export.
  virtual void updateReplayExportProgress() {}
  virtual bool pausesBackgroundTasksForPerformance() const { return false; }
  virtual bool locksOrientation() const { return false; }
  virtual bool usesImprovedFramePacing() const { return false; }
  virtual bool usesResponsiveMenuCanvas() const { return false; }
  // Exclusive input modes (live play, key capture) own their raw events.
  virtual bool controlNavigationEnabled() const { return true; }
  // An authored surface can keep its native shortcuts until the user
  // explicitly Tabs into the standard controls above it.
  virtual bool requiresExplicitControlFocus() const { return false; }
  virtual void appendNavigationRoots(std::vector<View *> &roots) {
    roots.insert(roots.end(), views.begin(), views.end());
  }
  // Custom drawing is conservative until its clocks and mutations are audited.
  // Service updates and deferred callbacks continue while presentation is idle.
  virtual bool needsContinuousPresentation() const { return true; }
  virtual EventHandleResult handleEvents(SDL_Event &event) {
    for (auto view : views) {
      if (!view->handleEvents(event)) {
        return {};
      }
    }
    return {};
  }
  virtual void update(float dt) = 0; // Update the scene logic
  void defer(const std::function<bool()> &func, Uint64 delay,
             bool shouldWaitFrame = false) {
    Uint64 time = SDL_GetTicks() + delay;
    if (deferred.find(time) == deferred.end()) {
      deferred[time] = {};
    }
    deferred[time].first =
        shouldWaitFrame ? context.currentFrame + 1 : context.currentFrame;
    deferred[time].second.push_back(func);
  }
  void postDeferred(std::function<bool()> func) {
    std::lock_guard lock(postedDeferredMutex_);
    postedDeferred_.push_back(std::move(func));
    ui::notifyCompletion();
  }
  void handleDeferred() {
    std::vector<std::function<bool()>> posted;
    {
      std::lock_guard lock(postedDeferredMutex_);
      posted.swap(postedDeferred_);
    }
    for (const auto &func : posted) defer(func, 0, true);
    if (deferred.empty()) {
      return;
    }

    Uint64 time = SDL_GetTicks();
    auto it = deferred.begin();
    while (it != deferred.end()) {
      if (it->first <= time) {
        if (it->second.first <= context.currentFrame) {
          for (const auto &func : it->second.second) {
            ui::invalidate();
            if (!func())
              return;
            if (isDead) {
              return;
            }
          }
          it = deferred.erase(it);
        } else {
          ++it;
        }
      } else {
        ++it;
      }
    }
  }
  // Render the scene (non-virtual public method)
  void render() {
    RenderContext renderContext(context.uiBatchRenderer);
    {
      RenderContext::UiBatchScope uiBatchScope(renderContext);
      for (auto view : views) {
        if (renderViewBeforeScene(view)) {
          view->render(renderContext);
        }
      }
    }
    renderScene(); // Additional custom rendering
    {
      RenderContext::UiBatchScope uiBatchScope(renderContext);
      for (auto view : views) {
        if (!renderViewBeforeScene(view)) {
          view->render(renderContext);
        }
      }
    }
  }

  // Cleanup resources when exiting the scene (non-virtual public method)
  inline void cleanup() {
    if (isCleaned) {
      return;
    }
    isDead = true;
    cleanupScene(); // Additional custom cleanup
    destroyOwnedViews();
    isCleaned = true;
  }

  inline void prepareForUse() {
    languageRevision_ = i18n::revision();
    isDead = false;
    isCleaned = false;
    exclusiveActionPending_ = false;
    deferred.clear();
    clearPostedDeferred();
  }

  inline void addView(View *view) {
    if (view == nullptr) {
      return;
    }
    std::unique_ptr<View> pending(view);
    views.push_back(view);
    pending.release();
    ui::invalidate();
  }

  virtual ~Scene() { destroyOwnedViews(); }

protected:
  // Competing playback and navigation buttons share one next-frame slot.
  // Release it before invoking the action so failures and return from a
  // retained scene accept a fresh request.
  bool exclusiveActionPending_ = false;
  void deferExclusiveAction(std::function<bool()> action) {
    if (exclusiveActionPending_) return;
    defer([this, action = std::move(action)] {
      exclusiveActionPending_ = false;
      return action();
    }, 0, true);
    exclusiveActionPending_ = true;
  }

  // Protected virtual methods for customization by derived classes
  virtual bool renderViewBeforeScene(const View *view) const { return true; }

  virtual void renderScene() = 0;

  virtual void cleanupScene() = 0;

  ApplicationContext &context;

private:
  void clearPostedDeferred() {
    std::vector<std::function<bool()>> discarded;
    {
      std::lock_guard lock(postedDeferredMutex_);
      discarded.swap(postedDeferred_);
    }
    // Release captured resources after unlocking so cleanup can post new work.
  }

  void destroyOwnedViews() {
    for (auto *view : views) {
      delete view;
    }
    views.clear();
    deferred.clear();
    clearPostedDeferred();
  }

  std::mutex postedDeferredMutex_;
  std::vector<std::function<bool()>> postedDeferred_;
  bool isDead = false;
  bool isCleaned = false;
  std::uint64_t languageRevision_ = i18n::revision();
};
