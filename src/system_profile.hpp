// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "calibration.hpp"
#include "smoothing.hpp"

namespace yy::desktop {
// Keep the Wizard and the bounded desktop test on identical settings.
inline Settings smoothingFor(Values target) {
  return {
      TRUE,
      UINT(target[3] ? FE_FONTSMOOTHINGCLEARTYPE : FE_FONTSMOOTHINGSTANDARD),
      target[0]};
}
struct SystemProfile {
  Calibration display;
  Snapshot desktop;
  void apply(auto &device, auto &system, Values target) const {
    auto before = device.read();
    display.apply(device, target);
    try {
      desktop.apply(system, smoothingFor(target));
    } catch (...) {
      // Preserve any original snapshot from an earlier successful apply.
      if (device.read() == target && before != target)
        display.apply(device, before);
      throw;
    }
  }
  bool restore(auto &device, auto &system) const {
    bool displayRestored = false;
    try {
      displayRestored = !display.available() || display.restore(device);
    } catch (...) {
      if (desktop.available())
        desktop.restore(system);
      throw;
    }
    bool gdiRestored = !desktop.available() || desktop.restore(system);
    return displayRestored && gdiRestored;
  }
};
} // namespace yy::desktop
