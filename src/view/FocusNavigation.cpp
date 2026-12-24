#include "FocusNavigation.h"

#include "OverlayPortal.h"
#include "ScrollView.h"

#include <limits>
#include <tuple>

namespace {
using A = NavigationAction;

bool visible(const View *view) {
  return view && view->getVisible() && YGNodeStyleGetDisplay(view->getNode()) != YGDisplayNone;
}

bool intersects(const View &control, const View &viewport) {
  return control.getY() < viewport.getContentY() + viewport.getContentHeight() &&
         control.getY() + control.getHeight() > viewport.getContentY() &&
         control.getX() < viewport.getContentX() + viewport.getContentWidth() &&
         control.getX() + control.getWidth() > viewport.getContentX();
}

struct Target {
  View *view;
  std::vector<View *> path;
  std::vector<ScrollView *> scrolls;
  bool inViewport() const {
    return std::ranges::all_of(scrolls, [&](auto *scroll) { return intersects(*view, *scroll); });
  }
  void reveal() const {
    for (auto it = scrolls.rbegin(); it != scrolls.rend(); ++it) (*it)->revealControl(*view);
  }
};

// Sort visual rows in a separate pass. A tolerance inside a pairwise sort
// comparator would not define a strict order for staggered controls.
void orderRows(std::vector<Target> &targets, std::size_t first, std::size_t last,
               std::size_t depth = 0) {
  auto anchor = [depth](const Target &t) -> View * {
    return depth < t.scrolls.size() ? t.scrolls[depth] : t.view;
  };
  auto start = targets.begin() + first, end = targets.begin() + last;
  std::stable_sort(start, end, [&](const auto &a, const auto &b) {
    return anchor(a)->getY() < anchor(b)->getY();
  });
  while (start != end) {
    int rowBottom = anchor(*start)->getY() + anchor(*start)->getHeight();
    auto rowEnd = start + 1;
    for (; rowEnd != end; ++rowEnd) {
      auto *v = anchor(*rowEnd);
      if (v->getY() >= rowBottom) break;
      rowBottom = std::min(rowBottom, v->getY() + v->getHeight());
    }
    std::stable_sort(start, rowEnd, [&](const auto &a, const auto &b) {
      return anchor(a)->getX() < anchor(b)->getX();
    });
    // Keep a scroll viewport in one tab position, then order its contents.
    // Scrolling it must not move its off-screen buttons before the header.
    for (auto it = start; it != rowEnd;) {
      auto next = it + 1;
      while (next != rowEnd && anchor(*next) == anchor(*it)) ++next;
      if (next - it > 1 && depth < it->scrolls.size())
        orderRows(targets, it - targets.begin(), next - targets.begin(), depth + 1);
      it = next;
    }
    start = rowEnd;
  }
}

struct Axis {
  float center;
  float radius;
};

std::pair<Axis, Axis> axes(const View &view, bool horizontal) {
  const Axis x{view.getX() + view.getWidth() * 0.5f, view.getWidth() * 0.5f};
  const Axis y{view.getY() + view.getHeight() * 0.5f, view.getHeight() * 0.5f};
  return horizontal ? std::pair{x, y} : std::pair{y, x};
}

const Target &neighbor(const std::vector<Target> &targets, const Target &from, A action) {
  const bool horizontal = action == A::Left || action == A::Right;
  const int sign = action == A::Left || action == A::Up ? -1 : 1;
  const auto [primary, cross] = axes(*from.view, horizontal);
  const auto *best = &from;
  auto bestScore = std::pair{true, std::numeric_limits<float>::infinity()};
  for (const auto &to : targets) {
    if (&to == &from) continue;
    const bool sameScroller = !from.scrolls.empty() && from.scrolls == to.scrolls;
    if (!sameScroller && !to.inViewport()) continue;
    const auto [p, c] = axes(*to.view, horizontal);
    const float forward = sign * (p.center - primary.center);
    const float offset = std::abs(c.center - cross.center);
    // A wider or taller neighbor on the same row is not a vertical move.
    if (forward < std::min(p.radius, primary.radius)) continue;
    const float gap = std::max(0.0f, forward - p.radius - primary.radius);
    const float sideGap = std::max(0.0f, offset - c.radius - cross.radius);
    // Keep vertical traversal within the scroller while there are more rows.
    const bool exitsScroller = !horizontal && !sameScroller && !from.scrolls.empty();
    const auto score = std::pair{exitsScroller, gap + 2.5f * sideGap + 0.3f * offset + 0.1f * forward};
    if (score < bestScore) {
      bestScore = score;
      best = &to;
    }
  }
  return *best;
}
} // namespace

View *FocusNavigation::activeScope(Roots roots) {
  View *scope = nullptr;
  const auto visit = [&](auto &&self, View *view, bool presented) -> void {
    if (!visible(view)) return;
    if (presented || view->isFocusScope()) scope = view;
    const bool portal = dynamic_cast<OverlayPortal *>(view) != nullptr;
    view->visitNavigationChildren([&](View *child) { self(self, child, portal); });
  };
  for (auto *root : roots) visit(visit, root, false);
  return scope;
}

struct FocusNavigation::Layout {
  View *scope;
  std::vector<Target> targets;
  View *initial = nullptr;
  View *backAction = nullptr;
  View *requested = nullptr;
  View *editor = nullptr;
  std::vector<View *> roots;

  explicit Layout(Roots all) : scope(activeScope(all)) {
    if (scope) roots.push_back(scope);
    else for (auto *root : all) if (visible(root)) roots.push_back(root);
    std::vector<View *> path;
    std::vector<ScrollView *> scrolls;
    const auto visit = [&](auto &&self, View *view) -> void {
      if (!visible(view)) return;
      auto *scroll = dynamic_cast<ScrollView *>(view);
      if (scroll && (scroll->getContentWidth() <= 0 || scroll->getContentHeight() <= 0)) return;
      path.push_back(view);
      if (view->isEditingText()) editor = view;
      if (view->isFocusable() && view->getWidth() > 0 && view->getHeight() > 0) {
        targets.push_back({view, path, scrolls});
        if (view->focus_) {
          if (view->focus_->initial) initial = view;
          if (view->focus_->backAction) backAction = view;
          if (view->focus_->requested) requested = view;
        }
      }
      if (scroll) scrolls.push_back(scroll);
      view->visitNavigationChildren([&](View *child) { self(self, child); });
      if (scroll) scrolls.pop_back();
      path.pop_back();
    };
    for (auto *root : roots) visit(visit, root);
    orderRows(targets, 0, targets.size());
    std::stable_sort(targets.begin(), targets.end(), [](const auto &a, const auto &b) {
      auto order = [](const View *view) {
        const auto value = view->focus_ ? view->focus_->order : std::nullopt;
        return std::pair{!value.has_value(), value.value_or(0)};
      };
      return order(a.view) < order(b.view);
    });
  }

  auto find(View *view) { return std::ranges::find(targets, view, &Target::view); }

  View *replacement(const Location &location) const {
    // Settings and other retained panels can recreate every child. Prefer a
    // stable control name. For unnamed or repeated controls require the same
    // position and size, never an arbitrary adjacent action.
    View *match = nullptr;
    int matches = 0;
    for (const auto &target : targets) {
      auto *view = target.view;
      if (view->getName() != location.name) continue;
      if (view->getX() == location.x && view->getY() == location.y &&
          view->getWidth() == location.width && view->getHeight() == location.height)
        return view;
      match = view;
      ++matches;
    }
    return !location.name.empty() && matches == 1 ? match : nullptr;
  }
};

View *FocusNavigation::editingControl(Roots roots) {
  View *editor = nullptr;
  const auto visit = [&](auto &&self, View *view) -> void {
    if (!visible(view) || editor) return;
    if (view->isEditingText()) editor = view;
    else view->visitNavigationChildren([&](View *child) { self(self, child); });
  };
  if (auto *scope = activeScope(roots)) visit(visit, scope);
  else for (auto *root : roots) visit(visit, root);
  return editor;
}

View *FocusNavigation::focused() const {
  if (auto link = current_.lock()) return link->view;
  return nullptr;
}

void FocusNavigation::focus(View *target) {
  if (target) location_.emplace(*target);
  else location_.reset();
  if (focused() == target) return;
  auto old = current_.lock();
  if (target) target->focusBinding();
  const Link next = target ? target->focus_ : nullptr;
  current_ = next;
  ui::invalidate();
  if (old) {
    old->focused = old->adjusting = false;
    if (auto changed = old->changed) changed(false);
  }
  if (auto selected = next.lock(); selected && selected->view && selected == current_.lock()) {
    selected->focused = true;
    if (auto changed = selected->changed) changed(true);
  }
}

void FocusNavigation::reset() {
  focus(nullptr);
  history_.clear();
}

void FocusNavigation::reconcile(Layout &layout, NavigationAction action) {
  View *target = focused();
  bool opened = false;
  bool closed = false;
  auto sameScope = [&](const Bookmark &item) {
    auto scope = item.scope.lock();
    return scope && scope->view == layout.scope;
  };
  if (!layout.scope || std::ranges::any_of(history_, sameScope)) {
    while (!history_.empty() && !sameScope(history_.back())) {
      auto opener = history_.back().opener.lock();
      target = opener ? opener->view : nullptr;
      history_.pop_back();
      closed = true;
    }
  } else {
    layout.scope->focusBinding();
    history_.push_back({layout.scope->focus_, current_});
    target = nullptr;
    opened = true;
  }
  if (!opened && !closed && needsRefresh()) target = layout.replacement(*location_);
  if (layout.find(target) == layout.targets.end()) target = nullptr;
  // A pointer-opened scope starts Tab traversal at the requested edge.
  // Only auto-focus its first visible control when a previous keyboard
  // action opened it, never in response to an unprompted Confirm.
  const bool entering = action != A::Next && action != A::Previous && action != A::None;
  if (!target && (entering || (opened && action == A::None))) {
    target = layout.initial;
    if (!target && opened && action == A::None) {
      auto it = std::ranges::find_if(layout.targets, &Target::inViewport);
      if (it != layout.targets.end()) target = it->view;
    }
  }
  if (layout.requested) {
    target = layout.requested;
    target->focus_->requested = false;
  }
  if (layout.editor) target = layout.editor;
  if (target != focused()) {
    if (auto it = layout.find(target); it != layout.targets.end()) it->reveal();
  }
  focus(target);
}

void FocusNavigation::refresh(Roots roots) {
  Layout layout(roots);
  reconcile(layout, A::None);
}

bool FocusNavigation::handleShortcut(Roots roots, const NavigationShortcut &shortcut) {
  Layout layout(roots);
  if (layout.editor) return false;
  // Offering a shortcut must not change focus if no extension claims it.
  auto *current = focused();
  if (!location_) current = layout.initial;
  if (layout.find(current) == layout.targets.end()) current = nullptr;
  return extend(layout, current, A::None, 0, &shortcut);
}

bool FocusNavigation::extend(Layout &layout, View *current, NavigationAction action,
                             int count, const NavigationShortcut *shortcut) {
  auto *previous = focused();
  std::optional<View::EventDispatchLifetime> target;
  if (current) target.emplace(*current);
  auto &targets = layout.targets;
  auto it = layout.find(current);
  auto offer = [&](View *owner) {
    if (!owner->focus_ || owner->focus_->extensions.empty()) return false;
    // Extensions may remove themselves, remount controls or leave the scene.
    View::EventDispatchLifetime lifetime(*owner);
    std::vector<std::weak_ptr<View::NavigationHandler>> extensions;
    extensions.reserve(owner->focus_->extensions.size());
    for (const auto &entry : owner->focus_->extensions) extensions.push_back(entry.second);
    for (const auto &extension : extensions) {
      auto handle = extension.lock();
      if (!handle) continue;
      if (shortcut) {
        auto *handler = std::get_if<View::ShortcutExtension>(handle.get());
        if (handler && *handler && (*handler)(*shortcut, current)) return true;
      } else {
        auto *handler = std::get_if<View::NavigationExtension>(handle.get());
        if (handler && *handler && (*handler)(action, count, current)) return true;
      }
      if (!lifetime.alive() || (target && !target->alive()) || focused() != previous) return true;
    }
    return false;
  };
  if (it != targets.end()) {
    for (auto path = it->path.rbegin(); path != it->path.rend(); ++path)
      if (offer(*path)) return true;
  }
  for (auto *root : layout.roots) {
    // Individual controls can be roots too. A shortcut on one such control
    // must not intercept another root's input.
    if (shortcut && root->isFocusable()) continue;
    if ((it == targets.end() || it->path.front() != root) && offer(root)) return true;
  }
  return false;
}

bool FocusNavigation::handle(Roots roots, NavigationAction action, int count) {
  if (action == A::None) return false;
  Layout layout(roots);
  auto &targets = layout.targets;
  const bool tab = action == A::Next || action == A::Previous;
  const bool hadFocus = location_.has_value();
  auto *previous = focused();
  reconcile(layout, action);
  auto *current = focused();
  if (hadFocus && action == A::Confirm && (!previous || current != previous)) return true;
  auto it = layout.find(current);
  if (layout.editor && (layout.editor->hasComposition() ||
      (!tab && action != A::Confirm && action != A::Back &&
       action != A::CycleTab && action != A::SelectTab))) return false;

  if (extend(layout, current, action, count, nullptr)) return true;
  if (current && current->navigate(action, count)) return true;
  if (action == A::Back) {
    if (layout.backAction) return layout.backAction->navigate(A::Confirm, 1);
    for (auto *root : layout.roots) {
      if (root->focus_ && root->focus_->back) {
        auto back = root->focus_->back;
        back();
        return true;
      }
    }
    if (!layout.scope && current && layout.initial && layout.initial != current) {
      layout.initial->requestFocus();
      return true;
    }
    return false;
  }
  if (targets.empty()) return false;
  const Target *next = nullptr;
  if (tab || action == A::Steps) {
    const int size = static_cast<int>(targets.size());
    const int delta = action == A::Previous ? -count : count;
    const int index = it == targets.end() ? (delta > 0 ? -1 : 0) : static_cast<int>(it - targets.begin());
    next = &targets[((index + delta % size) % size + size) % size];
  } else if (action == A::First || action == A::Last) {
    next = action == A::First ? &targets.front() : &targets.back();
  } else if (action == A::Up || action == A::Down || action == A::Left || action == A::Right) {
    next = it == targets.end() ? &targets.front() : &neighbor(targets, *it, action);
  } else if (action == A::Confirm && !hadFocus && !current) {
    // An arbitrary first button could be destructive. The first press only
    // locates it unless the control explicitly declares itself the default.
    next = &targets.front();
  } else {
    return false;
  }
  if (layout.editor) {
    // Finishing an edit can destroy the entire panel. Resolve the request
    // against the next live layout instead of retaining the destination.
    next->view->requestFocus();
    layout.editor->navigate(A::Back, 1);
    return true;
  }
  next->reveal();
  focus(next->view);
  return true;
}
