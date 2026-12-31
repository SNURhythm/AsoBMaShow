#pragma once

#include "../input/NavigationAction.h"

#include <algorithm>
#include <utility>
#include <vector>

class View;

namespace navigation {
// Use the strip's displayed order, which need not match enum values. Keep the
// selected tab and the transition (including any pending work) with the owner.
template <typename Tab, typename Select>
auto tabSwitcher(std::vector<Tab> tabs, Tab &selected, Select select) {
  return [tabs = std::move(tabs), &selected, select = std::move(select)](
             NavigationAction action, int argument, View *) {
    const int count = static_cast<int>(tabs.size());
    if (!count) return false;
    if (action == NavigationAction::CycleTab) {
      const auto current = std::ranges::find(tabs, selected);
      if (current == tabs.end()) return false;
      argument = (static_cast<int>(current - tabs.begin()) + argument % count + count) % count;
    } else if (action != NavigationAction::SelectTab) {
      return false;
    }
    if (argument < 0 || argument >= count) return false;
    select(tabs[argument]);
    return true;
  };
}
} // namespace navigation
