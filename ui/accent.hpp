// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#include "fluent_palette.hpp"
#include <cmath>
#include <optional>

namespace yy::accent {
inline constexpr unsigned lightBlue = 0x1079BC, sky = 0x73D6FF, navy = 0x1F4191;
inline S hex(unsigned rgb) {
  wchar_t text[8];
  swprintf_s(text, L"#%06X", rgb & 0xffffff);
  return text;
}
inline std::optional<unsigned> parse(S text) {
  if (text.starts_with(L'#')) text.erase(0, 1);
  if (text.size() != 6 || text.find_first_not_of(L"0123456789abcdefABCDEF") != S::npos)
    return {};
  return unsigned(std::stoul(text, nullptr, 16));
}
inline double luminance(unsigned rgb) {
  auto linear = [](unsigned byte) {
    double v = (byte & 255) / 255.;
    return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
  };
  return .2126 * linear(rgb >> 16) + .7152 * linear(rgb >> 8) + .0722 * linear(rgb);
}
inline unsigned onColor(unsigned rgb) {
  return luminance(rgb) > .179 ? 0 : 0xffffff;
}
inline unsigned mix(unsigned rgb, unsigned to, int percent) {
  unsigned result = 0;
  for (int bit : {0, 8, 16})
    result |= ((((rgb >> bit) & 255) * (100 - percent) +
                ((to >> bit) & 255) * percent + 50) / 100) << bit;
  return result;
}
inline unsigned textColor(unsigned rgb, bool dark) {
  for (int n = 0; n <= 100; n += 5) {
    unsigned c = mix(rgb, dark ? 0xffffff : 0, n);
    if (dark ? luminance(c) >= .34 : luminance(c) <= .125)
      return c;
  }
  return dark ? 0xffffff : 0;
}
struct Choice {
  int mode{};
  unsigned custom{sky};
  static Choice read(const Ini &config) {
    return {int(std::clamp(config.number(L"YeyeType", L"AccentMode", 0), 0., 2.)),
            parse(config.get(L"YeyeType", L"AccentColor")).value_or(sky)};
  }
  void write(Ini &config) const {
    config.set(L"YeyeType", L"AccentMode", std::to_wstring(mode));
    config.set(L"YeyeType", L"AccentColor", hex(custom).substr(1));
  }
  // Use local theme resources. Windows mode and HighContrast inherit the
  // WinUI dictionaries, including changes made while the window is open.
  S brushes(bool dark) const {
    if (mode == 2) return {};
    const auto primary = mode == 1 ? custom : (dark ? sky : lightBlue);
    const auto secondary = mode == 1 ? textColor(custom, dark) : (dark ? sky : navy);
    const auto ink = onColor(primary);
    S xml;
    auto brush = [&](S const &key, unsigned value) {
      xml += L"<SolidColorBrush x:Key=\"" + key + L"\" Color=\"" + hex(value) + L"\"/>";
    };
    auto states = [&](S const &key, unsigned normal, unsigned hover, unsigned pressed) {
      brush(key, normal);
      brush(key + L"PointerOver", hover);
      brush(key + L"Pressed", pressed);
    };
    // Keep white labels and checkmarks readable through light-theme interaction states.
    const auto toward = !mode && !dark ? navy : ink;
    auto hover = mix(primary, toward, 6);
    auto pressed = mix(primary, toward, 12);
    brush(L"AccentFillColorDefaultBrush", primary);
    brush(L"AccentFillColorSecondaryBrush", mode ? hover : navy);

    brush(L"AccentFillColorTertiaryBrush", pressed);
    brush(L"AccentTextFillColorPrimaryBrush", secondary);
    brush(L"TextOnAccentFillColorPrimaryBrush", ink);
    for (auto key : {L"NavigationViewSelectionIndicatorForeground", L"SelectorBarItemPillFill",
                     L"ComboBoxItemPillFillBrush", L"ListViewItemSelectionIndicatorBrush",
                     L"TextControlBorderBrushFocused"})
      brush(key, primary);
    for (auto key : {L"AccentButtonBackground", L"CheckBoxCheckBackgroundFillChecked",
                     L"CheckBoxCheckBackgroundStrokeChecked", L"SliderThumbBackground",
                     L"SliderTrackValueFill"})
      states(key, primary, hover, pressed);
    for (auto key : {L"AccentButtonForeground", L"CheckBoxCheckGlyphForegroundChecked"})
      states(key, ink, onColor(hover), onColor(pressed));
    return xml;
  }
  S markup(S source) const {
    for (bool dark : {false, true}) {
      const S marker = dark ? L"<!--AccentDefault-->" : L"<!--AccentLight-->";
      const auto resources = brushes(dark);
      for (auto i = source.find(marker); i != S::npos; i = source.find(marker, i + resources.size()))
        source.replace(i, marker.size(), resources);
    }
    return source;
  }
};
} // namespace yy::accent
