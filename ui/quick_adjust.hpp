// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "locale.hpp"
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
namespace yy::quick {
using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Controls::Primitives;
using Automation::AutomationProperties;

struct Range {
  double value, low, high, step;
};
inline Range range(const ComboBox &box) {
  return {double(box.SelectedIndex()), 0, double(box.Items().Size()) - 1, 1};
}
inline Range range(const Slider &slider) {
  return {slider.Value(), slider.Minimum(), slider.Maximum(),
          slider.StepFrequency()};
}
inline Range range(const NumberBox &box) {
  return {box.Value(), box.Minimum(), box.Maximum(), box.SmallChange()};
}
inline void put(const ComboBox &box, double value) {
  box.SelectedIndex(int(value));
}
inline void put(const Slider &slider, double value) { slider.Value(value); }
inline void put(const NumberBox &box, double value) { box.Value(value); }

template <class T> void step(const T &control, int direction) {
  const auto r = range(control);
  if (!control.IsEnabled() || !std::isfinite(r.value) || r.high < r.low)
    return;
  double value = std::clamp(r.value + direction * r.step, r.low, r.high);
  put(control, std::round(value * 1000000.) / 1000000.);
}

inline RepeatButton arrow(bool up, const S &label) {
  RepeatButton button;
  button.Width(32);
  button.MinHeight(32);
  button.VerticalAlignment(VerticalAlignment::Stretch);
  button.Padding({0, 0, 0, 0});
  FontIcon icon;
  icon.Glyph(up ? L"\xE710" : L"\xE738");
  icon.FontSize(12);
  button.Content(icon);
  const auto text = hstring(S(tr(up ? L"增大" : L"减小")) + label);
  AutomationProperties::SetName(button, text);
  ToolTipService::SetToolTip(button, box_value(text));
  return button;
}

// The center field remains the single source of truth for bounds, step,
// keyboard input, focus, validation and the existing change handlers.
template <class T> void attach(Grid grid, const T &field) {
  for (int i = 0; i < 3; i++) {
    ColumnDefinition col;
    col.Width({1, i == 1 ? GridUnitType::Star : GridUnitType::Auto});
    grid.ColumnDefinitions().Append(col);
  }
  Grid::SetColumn(field, 1);
  auto label = S(AutomationProperties::GetName(field));
  auto down = arrow(false, label), up = arrow(true, label);
  Grid::SetColumn(up, 2);
  grid.Children().InsertAt(0, down);
  grid.Children().Append(up);
  auto refresh = [lo = make_weak(down), hi = make_weak(up),
                  target = make_weak(field)](auto &&, auto &&) {
    auto control = target.get();
    auto left = lo.get(), right = hi.get();
    if (!control || !left || !right)
      return;
    auto r = range(control);
    left.IsEnabled(control.IsEnabled() && r.value > r.low + 1e-8);
    right.IsEnabled(control.IsEnabled() && r.value >= r.low &&
                    r.value < r.high - 1e-8);
  };
  if constexpr (std::is_same_v<T, ComboBox>)
    field.SelectionChanged(refresh);
  else {
    field.ValueChanged(refresh);
    using Bounds = std::conditional_t<std::is_same_v<T, Slider>, RangeBase, T>;
    field.RegisterPropertyChangedCallback(Bounds::MinimumProperty(), refresh);
    field.RegisterPropertyChangedCallback(Bounds::MaximumProperty(), refresh);
  }
  field.IsEnabledChanged(refresh);
  refresh(nullptr, nullptr);
  down.Click([target = make_weak(field)](auto &&, auto &&) {
    if (auto c = target.get())
      step(c, -1);
  });
  up.Click([target = make_weak(field)](auto &&, auto &&) {
    if (auto c = target.get())
      step(c, 1);
  });
}
} // namespace yy::quick
