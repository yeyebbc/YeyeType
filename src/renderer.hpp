// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"

struct IDWriteTextLayout;

namespace yy {
enum class Backend { Gdi, DirectWrite, Direct2D };

// Counts describe glyphs dispatched by the custom renderer (including spaces).
// A full native draw, e.g. when disabled, has no per-glyph instrumentation.
struct RenderStats {
  unsigned freeTypeGlyphs{}, nativeGlyphs{}, colorGlyphs{}, faces{};
  bool nativeLayout{}, clipped{};
};

// Family names for local preview selection, in the current Windows locale.
std::vector<S> fontFamilies();

struct Image {
  int width, height;
  std::vector<unsigned> pixels;
  RenderStats stats;
  Image(int w, int h);
  void bmp(const fs::path &file) const;
};

inline double directWriteGamma(const Ini &ini) {
  const double g = ini.number(L"General", L"GammaValue", 1.0);
  return std::clamp(
      ini.number(L"DirectWrite", L"GammaValue", g * g > 1.3 ? g * g / 2 : .7),
      0.1, 5.);
}
struct TextStyle {
  bool bold = false;
  bool italic = false;
  unsigned foreground = 0, background = 0xffffff;
};
// Opaque BGRA, top down, at device pixel size. Caller initializes COM.
Image render(const Ini &profile, Backend api, S family, S text, int px,
             bool enabled = true, int width = 500, TextStyle style = {});

// Draw an existing DirectWrite layout, retaining its shaping, fallback fonts,
// sizes and positions. The viewport is in pixels; origin and layout are in
// DIPs. foreground/background are opaque 0xRRGGBB. enabled=false draws via
// Windows.
struct LayoutOptions {
  int width, height;
  float pixelsPerDip = 1, x = 0, y = 0;
  unsigned foreground = 0x000000, background = 0xffffff;
};
Image renderLayout(const Ini &profile, IDWriteTextLayout &layout,
                   LayoutOptions options, bool enabled = true);
} // namespace yy
