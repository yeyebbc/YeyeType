// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "renderer.hpp"
#include <d2d1.h>
#include <dwrite_3.h>
#include <objbase.h>
#include <wincodec.h>

namespace yy::detail {
void gdi(Image &out, const Ini &profile, const S &family, const S &text, int px,
         bool active, TextStyle style, int left, int baseline);
template <typename T> struct Com {
  T *p = nullptr;
  Com() = default;
  Com(const Com &) = delete;
  Com &operator=(const Com &) = delete;
  Com(Com &&other) noexcept : p(other.p) { other.p = nullptr; }
  Com &operator=(Com &&other) noexcept {
    if (this != &other) {
      if (p)
        p->Release();
      p = other.p;
      other.p = nullptr;
    }
    return *this;
  }
  ~Com() {
    if (p)
      p->Release();
  }
  T *operator->() const { return p; }
};
inline void ok(HRESULT hr) {
  if (FAILED(hr))
    throw std::runtime_error("Windows graphics failed " + std::to_string(hr));
}
struct Pixels {
  BYTE *data;
  int width, height;
  UINT pitch;
};
// Apply pair kerning only to layouts that this library owns. A host layout
// already carries final positions, including OpenType and bidi adjustments.
void setKerning(const Ini &profile, const S &family, IDWriteTextLayout &layout,
                UINT32 length);

class Canvas {
  Com<ID2D1Factory> d2;
  Com<IWICImagingFactory> im;

public:
  LayoutOptions view;
  Com<IWICBitmap> bitmap;
  Com<ID2D1RenderTarget> target;
  Com<ID2D1SolidColorBrush> brush;
  explicit Canvas(LayoutOptions options);
  void clear();
  void copy(Image &image) const;
  void native(IDWriteTextLayout &layout);
};

// Invoke only while layout and surface are alive. Returns false to redraw the
// whole layout in Windows when a run cannot be represented reliably.
bool drawShaped(const Ini &profile, IDWriteTextLayout &layout, Canvas &canvas,
                RenderStats &stats);
} // namespace yy::detail
