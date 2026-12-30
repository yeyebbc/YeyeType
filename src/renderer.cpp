// SPDX-License-Identifier: GPL-3.0-only
#include "calibration.hpp"
#include "dw_params.hpp"
#include "raster.hpp"
namespace yy {
using detail::Canvas;
using detail::Com;
using detail::ok;

std::vector<S> fontFamilies() {
  Com<IDWriteFactory> factory;
  Com<IDWriteFontCollection> collection;
  ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                         (IUnknown **)&factory.p));
  ok(factory->GetSystemFontCollection(&collection.p));
  wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
  GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
  std::vector<S> list;
  for (UINT32 i = 0; i < collection->GetFontFamilyCount(); ++i) {
    Com<IDWriteFontFamily> family;
    Com<IDWriteLocalizedStrings> labels;
    if (FAILED(collection->GetFontFamily(i, &family.p)) ||
        FAILED(family->GetFamilyNames(&labels.p)) || !labels->GetCount())
      continue;
    UINT32 ix = 0, len = 0;
    BOOL found = FALSE;
    if (FAILED(labels->FindLocaleName(locale, &ix, &found)) || !found)
      if (FAILED(labels->FindLocaleName(L"en-us", &ix, &found)) || !found)
        ix = 0;
    if (FAILED(labels->GetStringLength(ix, &len)) || !len || len >= 1024)
      continue;
    S name(len + 1, 0);
    if (FAILED(labels->GetString(ix, name.data(), len + 1)))
      continue;
    name.resize(len);
    list.push_back(std::move(name));
  }
  std::sort(list.begin(), list.end());
  list.erase(std::unique(list.begin(), list.end()), list.end());
  return list;
}
Image::Image(int w, int h) : width(w), height(h) {
  if (w <= 0 || h <= 0 || w > 16384 || h > 16384 ||
      size_t(w) * h > 32 * 1024 * 1024)
    throw std::invalid_argument("Invalid image size");
  pixels.assign(size_t(w) * h, 0xffffffffu);
}
void Image::bmp(const fs::path &file) const {
  BITMAPINFOHEADER b{};
  b.biSize = sizeof b;
  b.biWidth = width;
  b.biHeight = -height;
  b.biPlanes = 1;
  b.biBitCount = 32;
  BITMAPFILEHEADER h{};
  h.bfType = 0x4d42;
  h.bfOffBits = sizeof h + sizeof b;
  h.bfSize = h.bfOffBits + DWORD(pixels.size() * 4);
  std::ofstream o(file, std::ios::binary);
  o.exceptions(std::ios::failbit | std::ios::badbit);
  o.write((char *)&h, sizeof h)
      .write((char *)&b, sizeof b)
      .write((char *)pixels.data(), pixels.size() * 4);
}

namespace detail {
void setKerning(const Ini &ini, const S &family, IDWriteTextLayout &layout,
                UINT32 length) {
  auto individual = ini.get(L"Individual", family);
  auto fields = font::split(individual);
  if (ini.get(L"General", L"EnableKerning").empty() &&
      (fields.size() < 6 || fields[5].empty()))
    return;
  if (ini.names(L"Exclude").contains(font::familyName(family)))
    return;
  const auto options = font::Options::read(ini, individual);
  Com<IDWriteTextLayout1> v1;
  if (SUCCEEDED(layout.QueryInterface(IID_PPV_ARGS(&v1.p))))
    ok(v1->SetPairKerning(options.kerning != 0, {0, length}));
  Com<IDWriteFactory> factory;
  ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                         reinterpret_cast<IUnknown **>(&factory.p)));
  Com<IDWriteTypography> typography;
  ok(factory->CreateTypography(&typography.p));
  ok(typography->AddFontFeature(
      {DWRITE_FONT_FEATURE_TAG_KERNING, UINT32(options.kerning)}));
  ok(layout.SetTypography(typography.p, {0, length}));
}
Canvas::Canvas(LayoutOptions options) : view(options) {
  if (!std::isfinite(view.x) || !std::isfinite(view.y) ||
      !std::isfinite(view.pixelsPerDip) || view.pixelsPerDip <= 0 ||
      view.pixelsPerDip > 16)
    throw std::invalid_argument("Invalid scale or origin");
  ok(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2.p));
  ok(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                      IID_PPV_ARGS(&im.p)));
  ok(im->CreateBitmap(view.width, view.height, GUID_WICPixelFormat32bppBGR,
                      WICBitmapCacheOnLoad, &bitmap.p));
  auto props = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
      96 * view.pixelsPerDip, 96 * view.pixelsPerDip);
  ok(d2->CreateWicBitmapRenderTarget(bitmap.p, &props, &target.p));
  ok(target->CreateSolidColorBrush(D2D1::ColorF(view.foreground, 1.f),
                                   &brush.p));
}
void Canvas::clear() {
  target->BeginDraw();
  target->Clear(D2D1::ColorF(view.background, 1.f));
  ok(target->EndDraw());
}
void Canvas::copy(Image &image) const {
  ok(bitmap->CopyPixels(nullptr, view.width * 4, UINT(image.pixels.size() * 4),
                        (BYTE *)image.pixels.data()));
  for (auto &p : image.pixels)
    p |= 0xff000000;
}
void Canvas::native(IDWriteTextLayout &layout) {
  target->BeginDraw();
  target->Clear(D2D1::ColorF(view.background, 1.f));
  brush->SetColor(D2D1::ColorF(view.foreground, 1.f));
  target->DrawTextLayout({view.x, view.y}, &layout, brush.p,
                         D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
  ok(target->EndDraw());
}
} // namespace detail
struct Surface {
  HDC dc = CreateCompatibleDC(nullptr);
  HFONT font{};
  HBITMAP image{};
  ~Surface() {
    DeleteDC(dc);
    if (font)
      DeleteObject(font);
    if (image)
      DeleteObject(image);
  }
};
void detail::gdi(Image &out, const Ini &ini, const S &family, const S &text,
                 int px, bool active, TextStyle style, int left, int baseline) {
  Surface s;
  auto dc = s.dc;
  s.font = CreateFontW(-px, 0, 0, 0, style.bold ? FW_BOLD : FW_NORMAL,
                       style.italic, 0, 0, DEFAULT_CHARSET, 0, 0,
                       CLEARTYPE_QUALITY, 0, family.c_str());
  if (!s.font || !SelectObject(dc, s.font))
    throw std::runtime_error("No font");
  if (baseline < 0) {
    TEXTMETRICW metrics{};
    if (!GetTextMetricsW(dc, &metrics))
      throw std::runtime_error("Font metrics unavailable");
    baseline = (out.height - metrics.tmHeight) / 2 + metrics.tmAscent;
  }
  if (!active) {
    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof b;
    b.biWidth = out.width;
    b.biHeight = -out.height;
    b.biPlanes = 1;
    b.biBitCount = 32;
    void *bits = nullptr;
    s.image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!s.image || !SelectObject(dc, s.image))
      throw std::runtime_error("Cannot create DIB");
    SetTextColor(dc, font::swapRB(style.foreground));
    SetBkColor(dc, font::swapRB(style.background));
    RECT bounds{0, 0, out.width, out.height};
    ExtTextOutW(dc, 0, 0, ETO_OPAQUE, &bounds, nullptr, 0, nullptr);
    SetTextAlign(dc, TA_BASELINE);
    TextOutW(dc, left, baseline, text.c_str(), int(text.size()));
    GdiFlush();
    memcpy(out.pixels.data(), bits, out.pixels.size() * 4);
    return;
  }

  // Use the same face used for GDI metrics, including its collection index.
  Com<IDWriteFactory> factory;
  Com<IDWriteGdiInterop> interop;
  Com<IDWriteFontFace> face;
  ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                         (IUnknown **)&factory.p));
  ok(factory->GetGdiInterop(&interop.p));
  auto fallback = [&] {
    out.stats = {};
    out.stats.nativeLayout = true;
    detail::gdi(out, ini, family, text, px, false, style, left, baseline);
  };
  if (FAILED(interop->CreateFontFaceFromHdc(dc, &face.p)))
    return fallback();
  detail::Raster raster(ini, style.foreground);
  std::fill(out.pixels.begin(), out.pixels.end(),
            style.background | 0xff000000);
  auto ft = raster.face(face.p, float(px));
  if (!ft)
    return fallback();
  auto n = (int)text.size();
  std::vector<WORD> ids(n);
  std::vector<int> ends(n);
  SIZE size{};
  if (GetGlyphIndicesW(dc, text.c_str(), n, ids.data(),
                       GGI_MARK_NONEXISTING_GLYPHS) != DWORD(n))
    return fallback();
  // Preserve Windows fallback and cluster placement for text not mapped
  // one-to-one by the selected HFONT. Feed its GDI-compatible glyph runs
  // back to the same rasterizer instead of discarding the whole line.
  std::vector<WORD> types(n);
  bool complex = GetStringTypeW(CT_CTYPE3, text.data(), n, types.data()) &&
                 std::any_of(types.begin(), types.end(), [](WORD flags) {
                   return flags & (C3_NONSPACING | C3_DIACRITIC | C3_VOWELMARK |
                                   C3_HIGHSURROGATE | C3_LOWSURROGATE);
                 });
  bool missing = std::find(ids.begin(), ids.end(), 0xffff) != ids.end();
  if (missing && !ini.number(L"General", L"FontLink", 0))
    return fallback();
  if (missing || complex ||
      std::any_of(text.begin(), text.end(), [](wchar_t c) {
        return (c >= 0x590 && c <= 0x0fff) || c == 0x200d;
      })) {
    Com<IDWriteTextFormat> format;
    Com<IDWriteTextLayout> layout;
    ok(factory->CreateTextFormat(
        family.c_str(), nullptr,
        style.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
        style.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL, float(px), L"zh-CN", &format.p));
    ok(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
    ok(factory->CreateGdiCompatibleTextLayout(
        text.c_str(), UINT32(n), format.p, float(std::max(1, out.width - left)),
        float(out.height), 1.f, nullptr, TRUE, &layout.p));
    detail::setKerning(ini, family, *layout.p, UINT32(n));
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    if (FAILED(layout->GetLineMetrics(&line, 1, &lines)) || lines != 1)
      return fallback();
    Canvas canvas({out.width, out.height, 1.f, float(left),
                   float(baseline) - line.baseline, style.foreground,
                   style.background});
    if (!detail::drawShaped(ini, *layout.p, canvas, out.stats))
      return fallback();
    canvas.copy(out);
    return;
  }
  if (!GetTextExtentExPointI(dc, ids.data(), n, 0, nullptr, ends.data(), &size))
    return fallback();
  out.stats.faces = 1;
  detail::Pixels pixels{(BYTE *)out.pixels.data(), out.width, out.height,
                        UINT(out.width * 4)};
  std::vector<D2D1_POINT_2F> points(n);
  float correction = 0;
  for (int i = 0; i < n; ++i) {
    if (i)
      correction += raster.kern(*ft, ids[i - 1], ids[i]);
    points[i] = {float(left + (i ? ends[i - 1] : 0)) + correction,
                 float(baseline)};
  }
  if (!raster.run(pixels, *ft, ids.data(), points.data(), ids.size(), 1.f,
                  out.stats))
    return fallback();
}

namespace {
void configureMonitor(const Ini &ini, HMONITOR monitor, bool proposed,
                      ID2D1RenderTarget *rt) {
  // Re-read the current monitor independently from the long-lived layout
  // factory. This also keeps app-only rendering mode / hinting out of the
  // Windows comparison.
  Com<IDWriteFactory2> dw;
  Com<IDWriteRenderingParams> current;
  ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED,
                         __uuidof(IDWriteFactory2), (IUnknown **)&dw.p));
  ok(dw->CreateMonitorRenderingParams(monitor, &current.p));
  if (!proposed) {
    rt->SetTextRenderingParams(current.p);
    return;
  }
  const auto values = desktop::mapped(ini);
  Com<IDWriteRenderingParams2> defaults, target;
  ok(current->QueryInterface(IID_PPV_ARGS(&defaults.p)));
  ok(dw->CreateCustomRenderingParams(
      values[0] / 1000.f, values[1] / 100.f, values[2] / 100.f,
      values[3] / 100.f, defaults->GetPixelGeometry(),
      defaults->GetRenderingMode(), defaults->GetGridFitMode(), &target.p));
  rt->SetTextRenderingParams(target.p);
}

void configureWindows(const Ini &ini, IDWriteFactory *dw, ID2D1RenderTarget *rt,
                      Backend backend) {
  Com<IDWriteRenderingParams2> params;
  Com<IDWriteFactory2> dw2;
  // Parameter mapping adapted from MacType 05052e8 settings.cpp /
  // directwrite.cpp.
  auto values = yy::dw::read(ini);
  int mode = int(values.mode);
  if (mode == 6 && backend == Backend::DirectWrite)
    mode = 5;
  ok(dw->QueryInterface(IID_PPV_ARGS(&dw2.p)));
  ok(dw2->CreateCustomRenderingParams(
      values.gamma, values.contrast, values.contrast, values.level,
      values.geometry, (DWRITE_RENDERING_MODE)mode, values.grid, &params.p));
  rt->SetTextRenderingParams(params.p);
  if (mode == DWRITE_RENDERING_MODE_ALIASED)
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_ALIASED);
  else if (values.geometry == DWRITE_PIXEL_GEOMETRY_FLAT)
    rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
}
} // namespace
Image renderLayout(const Ini &profile, IDWriteTextLayout &layout,
                   LayoutOptions options, bool enabled) {
  Image out(options.width, options.height);
  Canvas canvas(options);
  if (enabled && profile.number(L"General", L"DirectWrite", 1)) {
    Com<IDWriteFactory> dw;
    ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown **>(&dw.p)));
    configureWindows(profile, dw.p, canvas.target.p, Backend::DirectWrite);
  }
  out.stats.nativeLayout = true;
  canvas.native(layout);
  canvas.copy(out);
  return out;
}
static Image renderImpl(const Ini &ini, Backend api, S family, S text, int px,
                        bool enabled, int width, HMONITOR monitor,
                        TextStyle style = {}) {
  if (px < 6 || px > 256 || width < 16 || width > 8192 || text.empty() ||
      text.size() > 4096)
    throw std::invalid_argument("Invalid sample");
  Image out(width, px * 2 + 12);
  if (api != Backend::Gdi && !ini.number(L"General", L"DirectWrite", 1))
    enabled = false;
  if (api == Backend::Gdi && enabled)
    family = font::substitute(ini, family);
  if (api == Backend::Gdi) {
    detail::gdi(out, ini, family, text, px, enabled, style, 8, px + 8);
    out.stats.nativeLayout |= !enabled;
    for (auto &p : out.pixels)
      p |= 0xff000000;
    return out;
  }
  Com<IDWriteFactory> dw;
  Com<IDWriteTextFormat> fmt;
  Com<IDWriteTextLayout> layout;
  ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                         (IUnknown **)&dw.p));
  ok(dw->CreateTextFormat(
      family.c_str(), nullptr,
      style.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
      style.italic ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL,
      DWRITE_FONT_STRETCH_NORMAL, float(px), L"zh-CN", &fmt.p));
  ok(fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
  Canvas canvas(
      {width, out.height, 1.f, 8.f, 6.f, style.foreground, style.background});
  if (monitor)
    configureMonitor(ini, monitor, enabled, canvas.target.p);
  else if (enabled)
    configureWindows(ini, dw.p, canvas.target.p, api);
  if (api == Backend::Direct2D) {
    auto rt = canvas.target.p;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(style.background, 1.f));
    rt->DrawText(text.c_str(), (UINT32)text.size(), fmt.p,
                 {8, 6, float(width), float(out.height)}, canvas.brush.p,
                 D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    ok(rt->EndDraw());
    out.stats.nativeLayout = true;
  } else {
    ok(dw->CreateTextLayout(text.c_str(), (UINT32)text.size(), fmt.p,
                            float(width - 8), float(out.height), &layout.p));
    out.stats.nativeLayout = true;
    canvas.native(*layout.p);
  }
  canvas.copy(out);
  return out;
}
Image render(const Ini &ini, Backend api, S family, S text, int px,
             bool enabled, int width, TextStyle style) {
  return renderImpl(ini, api, std::move(family), std::move(text), px, enabled,
                    width, nullptr, style);
}
Image desktop::previewDisplay(const Ini &ini, Backend api, S family, S text,
                              int px, bool proposed, int width,
                              HMONITOR monitor) {
  if (api != Backend::DirectWrite && api != Backend::Direct2D)
    throw std::invalid_argument("Display samples need a Windows renderer");
  if (!monitor)
    monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
  if (!monitor)
    throw std::runtime_error("No monitor to preview");
  return renderImpl(ini, api, std::move(family), std::move(text), px, proposed,
                    width, monitor);
}
} // namespace yy
