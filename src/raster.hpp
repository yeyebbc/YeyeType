// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "font_options.hpp"
#include "graphics.hpp"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <memory>

namespace yy::detail {
// One instance per draw. Faces and the backing DWrite file fragments cannot
// escape their owning library, and are never mutated from another thread.
class Raster {
  struct Font;
  struct Library {
    FT_Library p{};
    ~Library() {
      if (p)
        FT_Done_FreeType(p);
    }
  } library;
  std::vector<std::unique_ptr<Font>> faces;
  const Ini &profile;
  Names excluded, included;
  std::map<S, S> individual;
  font::Shadow shadow;
  int maxHeight{}, bolder{};
  bool hintSmall{};
  std::optional<std::array<int, 6>> geometry;
  std::optional<std::array<int, 5>> weights;
  BYTE tune[4][256]{};
  static constexpr int base = 0x4000;
  int alpha[256]{};
  int linear[256]{};
  BYTE encoded[base + 1]{};
  unsigned ink;
  void blend(Pixels dest, const FT_Bitmap &bm, int left, int top,
             RenderStats &stats, bool shade, bool bgr) const;
  bool draw(Pixels dest, Font &font, UINT16 glyph, float x, float y,
            RenderStats &stats, bool shade) const;

public:
  explicit Raster(const Ini &ini, unsigned foreground = 0);
  ~Raster();
  Raster(const Raster &) = delete;
  Raster &operator=(const Raster &) = delete;
  Font *face(IDWriteFontFace *source, float em);
  float kern(Font &font, UINT16 left, UINT16 right) const;
  bool run(Pixels dest, Font &font, const UINT16 *glyphs,
           const D2D1_POINT_2F *points, size_t count, float scale,
           RenderStats &stats) const;
};
} // namespace yy::detail
