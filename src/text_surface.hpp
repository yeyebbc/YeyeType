// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "renderer.hpp"
struct ID2D1RenderTarget;

namespace yy {
// A single line of UI text painted by the control that owns its device
// context. Width and height are device pixels; inset and em size are DIPs.
struct TextLine {
  S family = L"Segoe UI";
  float em = 14.0f;
  float inset = 8.0f;
  float pixelsPerDip = 1.f;
  unsigned foreground = 0x181818;
  unsigned background = 0xffffff;
  S locale = L"zh-CN";
  TextStyle style{};
};

// The baseline uses the same GDI metrics as the FreeType
// version. An inactive client also disables profile font substitutions.
Image renderLine(const Ini &profile, const TextLine &style, const S &text,
                 int width, int height, bool active, bool freeType);

// The caller owns the DC. A successful blit transfers the pixels one for one.
bool presentLine(HDC destination, POINT topLeft, const Image &image) noexcept;
// Within BeginDraw/EndDraw under the identity transform. The bounds are
// opaque device pixels. EndDraw and target loss remain with the owner.
bool presentLine(ID2D1RenderTarget &destination, POINT topLeft,
                 const Image &image) noexcept;
} // namespace yy
