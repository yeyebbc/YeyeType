// SPDX-License-Identifier: GPL-3.0-only
#include "text_surface.hpp"
#include "font_options.hpp"
#include "graphics.hpp"
namespace yy {
Image renderLine(const Ini &profile, const TextLine &style, const S &text,
                 int width, int height, bool active, bool freeType) {
  if (text.empty() || text.size() > 4096 || width < 1 || width > 16384 ||
      height < 1 || height > 2048 || !std::isfinite(style.em) || style.em < 4 ||
      style.em > 256 || !std::isfinite(style.pixelsPerDip) ||
      style.pixelsPerDip < .5 || style.pixelsPerDip > 8 ||
      !std::isfinite(style.inset) || style.inset < 0 || style.inset > 256)
    throw std::invalid_argument("Invalid text row");
  Image result(width, height);
  auto ink = style.style;
  ink.foreground = style.foreground;
  ink.background = style.background;
  const bool enabled = active && freeType;
  auto family =
      enabled ? font::substitute(profile, style.family) : style.family;
  detail::gdi(result, profile, family, text,
              std::max(1, int(std::lround(style.em * style.pixelsPerDip))),
              enabled, ink, int(std::lround(style.inset * style.pixelsPerDip)),
              -1);
  result.stats.nativeLayout |= !enabled;
  for (auto &pixel : result.pixels)
    pixel |= 0xff000000;
  return result;
}

bool presentLine(HDC destination, POINT origin, const Image &img) noexcept {
  if (!destination || img.width < 1 || img.height < 1 ||
      img.pixels.size() != size_t(img.width) * img.height)
    return false;
  BITMAPINFO info{};
  info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
  info.bmiHeader.biWidth = img.width;
  info.bmiHeader.biHeight = -img.height;
  info.bmiHeader.biPlanes = 1;
  info.bmiHeader.biBitCount = 32;
  info.bmiHeader.biCompression = BI_RGB;
  return SetDIBitsToDevice(destination, origin.x, origin.y, img.width,
                           img.height, 0, 0, 0, img.height, img.pixels.data(),
                           &info, DIB_RGB_COLORS) > 0;
}
bool presentLine(ID2D1RenderTarget &destination, POINT origin,
                 const Image &img) noexcept {
  if (img.width < 1 || img.height < 1 || img.width > 16384 ||
      img.height > 16384 || img.pixels.size() != size_t(img.width) * img.height)
    return false;
  D2D1_MATRIX_3X2_F transform;
  destination.GetTransform(&transform);
  if (!D2D1IsMatrixInvertible(&transform) || transform._11 != 1 ||
      transform._22 != 1 || transform._12 || transform._21 || transform._31 ||
      transform._32)
    return false;
  float dx, dy;
  destination.GetDpi(&dx, &dy);
  if (!(dx > 0 && dy > 0))
    return false;
  detail::Com<ID2D1Bitmap> bitmap;
  auto props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), dx,
      dy);
  if (FAILED(destination.CreateBitmap(
          D2D1::SizeU(UINT(img.width), UINT(img.height)), img.pixels.data(),
          UINT(img.width) * 4, props, &bitmap.p)))
    return false;
  auto bounds = D2D1::RectF(origin.x * 96.f / dx, origin.y * 96.f / dy,
                            (float(origin.x) + img.width) * 96.f / dx,
                            (float(origin.y) + img.height) * 96.f / dy);
  destination.DrawBitmap(bitmap.p, bounds, 1.f,
                         D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
  return true;
}
} // namespace yy
