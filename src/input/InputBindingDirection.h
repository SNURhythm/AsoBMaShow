#pragma once

#include "InputTypes.h"

namespace input {

// Resolve the sign of the physical sample without rewriting the saved binding.
inline ControlDirection effectiveAxisDirection(const InputBinding &binding) {
  const auto direction = binding.control.direction;
  if (!binding.inverted) return direction;
  if (direction == ControlDirection::Negative) return ControlDirection::Positive;
  if (direction == ControlDirection::Positive) return ControlDirection::Negative;
  return direction;
}

inline bool bindingsShareControl(const InputBinding &left,
                                 const InputBinding &right) {
  const auto &a = left.control;
  const auto &b = right.control;
  if (a.kind != ControlKind::Axis || b.kind != ControlKind::Axis) {
    return a == b;
  }
  if (a.deviceId != b.deviceId || a.deviceClass != b.deviceClass ||
      a.index != b.index) {
    return false;
  }
  const auto first = effectiveAxisDirection(left);
  const auto second = effectiveAxisDirection(right);
  return first == second || first == ControlDirection::Any ||
         second == ControlDirection::Any;
}

} // namespace input
