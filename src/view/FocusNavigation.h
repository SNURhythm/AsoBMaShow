#pragma once

#include "View.h"

// A single foreground navigator. It owns no views and never caches a layout
// between actions. Modal scopes remember the control that opened them.
class FocusNavigation final {
public:
  using Roots = std::span<View *const>;
  bool handle(Roots roots, NavigationAction action, int count = 1);
  bool handleShortcut(Roots roots, const NavigationShortcut &shortcut);
  void refresh(Roots roots);
  void reset();
  [[nodiscard]] View *focused() const;
  [[nodiscard]] bool active() const { return !current_.expired(); }
  [[nodiscard]] bool needsRefresh() const { return location_ && current_.expired(); }
  [[nodiscard]] static View *editingControl(Roots roots);
  [[nodiscard]] static View *activeScope(Roots roots);

private:
  using Link = std::weak_ptr<View::FocusBinding>;
  struct Bookmark {
    Link scope;
    Link opener;
  };
  struct Location {
    std::string name;
    int x, y, width, height;
    explicit Location(const View &view)
        : name(view.getName()), x(view.getX()), y(view.getY()),
          width(view.getWidth()), height(view.getHeight()) {}
  };
  Link current_;
  std::optional<Location> location_;
  std::vector<Bookmark> history_;
  struct Layout;
  void focus(View *target);
  void reconcile(Layout &layout, NavigationAction action);
  bool extend(Layout &, View *target, NavigationAction, int, const NavigationShortcut *);
};
