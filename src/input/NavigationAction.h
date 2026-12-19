#pragma once

// Logical actions shared by physical input, focus traversal and controls.
enum class NavigationAction {
  None, Next, Previous, Up, Down, Left, Right, Steps, First, Last, PageUp,
  PageDown, Confirm, Back, Options, Search, SwitchPane, SwitchTab, SelectTab, CycleTab
};

[[nodiscard]] constexpr bool isRowNavigation(NavigationAction action) {
  using A = NavigationAction;
  return action == A::Up || action == A::Down || action == A::Steps ||
         action == A::First || action == A::Last ||
         action == A::PageUp || action == A::PageDown;
}
