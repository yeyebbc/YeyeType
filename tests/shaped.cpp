// SPDX-License-Identifier: GPL-3.0-only
#include "graphics.hpp"
#include <array>
#include <cmath>
#include <dwrite_3.h>
#include <iostream>
#include <objbase.h>
using namespace yy;
constexpr auto custom = Backend::Gdi;
#define CHECK(expr)                                                            \
  do {                                                                         \
    if (!(expr))                                                               \
      throw std::runtime_error("line " + std::to_string(__LINE__) +            \
                               ": " #expr);                                    \
  } while (0)

// Independent DirectWrite layouts exercise the host API without using
// YeyeType's convenience path or relying on a configurable desktop profile.
struct TestLayout {
  yy::detail::Com<IDWriteFactory> factory;
  yy::detail::Com<IDWriteTextFormat> format;
  yy::detail::Com<IDWriteTextLayout> layout;
  TestLayout(S text, S family = L"Segoe UI", float px = 22, float width = 440,
             float height = 120) {
    CHECK(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                        __uuidof(IDWriteFactory),
                                        (IUnknown **)&factory.p)));
    CHECK(SUCCEEDED(factory->CreateTextFormat(
        family.c_str(), nullptr, DWRITE_FONT_WEIGHT_REGULAR,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, px, L"zh-CN",
        &format.p)));
    CHECK(SUCCEEDED(factory->CreateTextLayout(text.c_str(), UINT32(text.size()),
                                              format.p, width, height,
                                              &layout.p)));
  }
  DWRITE_TEXT_METRICS metrics() const {
    DWRITE_TEXT_METRICS m{};
    CHECK(SUCCEEDED(layout->GetMetrics(&m)));
    return m;
  }
};
// Isolate the internal fallback glyph-run sink. Production DirectWrite
// layouts must use only native drawing, regardless of the old hybrid key.
Image fallbackRuns(const Ini &p, IDWriteTextLayout &layout,
                   LayoutOptions options, bool enabled = true) {
  if (!enabled)
    return renderLayout(p, layout, options, false);
  Image out(options.width, options.height);
  detail::Canvas canvas(options);
  if (!detail::drawShaped(p, layout, canvas, out.stats))
    return renderLayout(p, layout, options, false);
  canvas.copy(out);
  return out;
}
struct Bounds {
  int x0, y0, x1 = 0, y1 = 0;
};
Bounds box(const Image &im, unsigned background = 0xffffff) {
  Bounds r{im.width, im.height};
  for (int i = 0; i < im.width * im.height; ++i) {
    auto c = im.pixels[i];
    CHECK((c >> 24) == 255);
    if ((c & 0xffffff) == background)
      continue;
    auto x = i % im.width, y = i / im.width;
    r.x0 = std::min(r.x0, x);
    r.x1 = std::max(r.x1, x);
    r.y0 = std::min(r.y0, y);
    r.y1 = std::max(r.y1, y);
  }
  CHECK(r.x0 < r.x1 && r.y0 < r.y1);
  return r;
}
void boundsAgree(const Image &a, const Image &b, int tolerance = 3) {
  auto x = box(a), y = box(b);
  CHECK(std::abs(x.x0 - y.x0) <= tolerance &&
        std::abs(x.y1 - y.y1) <= tolerance);
  CHECK(std::abs(x.x1 - y.x1) <= tolerance &&
        std::abs(x.y0 - y.y0) <= tolerance);
}
void testLayout(Ini ini) {
  TestLayout page(L"AV fi e\u0301 · 你好\nالسَّلَامُ عَلَيْكُمْ  123\nText layout");
  auto &layout = *page.layout.p;
  CHECK(SUCCEEDED(layout.SetFontSize(28, {0, 2})));
  CHECK(SUCCEEDED(layout.SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {0, 2})));
  CHECK(SUCCEEDED(layout.SetFontFamilyName(L"Bahnschrift", {0, 2})));
  const auto nativeMetrics = page.metrics();
  CHECK(nativeMetrics.lineCount == 3);
  for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
    LayoutOptions options{int(480 * scale), int(164 * scale), scale, 11.f, 9.f};
    auto native = renderLayout(ini, layout, options);
    CHECK(native.stats.nativeLayout && !native.stats.freeTypeGlyphs);
    auto a = fallbackRuns(ini, layout, options);
    auto b = fallbackRuns(ini, layout, options, false);
    CHECK(a.stats.freeTypeGlyphs >= 15 && a.stats.faces >= 2 &&
          !a.stats.clipped);
    CHECK(a.pixels != b.pixels && b.stats.nativeLayout);
    boundsAgree(a, b);
    auto after = page.metrics();
    CHECK(nativeMetrics.width == after.width &&
          nativeMetrics.height == after.height &&
          nativeMetrics.lineCount == after.lineCount);
    if (scale == 1.25f)
      a.bmp("layout-125.bmp");
    options.foreground = 0xf2f3f4;
    options.background = 0x14171a;
    auto dark = fallbackRuns(ini, layout, options);
    CHECK(dark.pixels.front() == 0xff14171a);
    auto darkBounds = box(dark, options.background);
    CHECK(darkBounds.y0 >= 0);
    CHECK(dark.stats.freeTypeGlyphs == a.stats.freeTypeGlyphs);
    CHECK(std::any_of(dark.pixels.begin(), dark.pixels.end(),
                      [](unsigned c) { return (c & 255) > 225; }));
    if (scale == 1.25f)
      dark.bmp("layout-125-dark.bmp");
  }
  // Same exact shaped glyphs must translate by an integer pixel offset.
  auto base = fallbackRuns(ini, layout, {480, 150, 1, 8, 6});
  auto shifted = fallbackRuns(ini, layout, {480, 150, 1, 17, 13});
  for (int y = 0; y < base.height - 7; y++)
    for (int x = 0; x < base.width - 9; x++)
      CHECK(base.pixels[y * 480 + x] == shifted.pixels[(y + 7) * 480 + x + 9]);
  // Explicit clipping at the pixel viewport.
  auto crop = fallbackRuns(ini, layout, {82, 38, 1, -6, -2});
  CHECK(crop.stats.clipped);
  for (int y = 0; y < crop.height; y++)
    for (int x = 0; x < crop.width; x++)
      CHECK(crop.pixels[y * crop.width + x] ==
            base.pixels[(y + 8) * 480 + x + 14]);
  CHECK(SUCCEEDED(layout.SetUnderline(TRUE, {0, 2})));
  auto decorated = fallbackRuns(ini, layout, {480, 150, 1, 8, 6});
  auto reference = fallbackRuns(ini, layout, {480, 150, 1, 8, 6}, false);
  decorated.bmp("decorated.bmp");
  reference.bmp("decorated-ref.bmp");
  CHECK(decorated.stats.freeTypeGlyphs > 0);
  CHECK(decorated.pixels != base.pixels);
  CHECK(SUCCEEDED(layout.SetStrikethrough(TRUE, {3, 2})));
  auto strike = fallbackRuns(ini, layout, {480, 150, 1, 8, 6});
  CHECK(strike.pixels != decorated.pixels && strike.stats.freeTypeGlyphs > 0);
  yy::detail::Com<IDWriteInlineObject> ellipsis;
  CHECK(SUCCEEDED(
      page.factory->CreateEllipsisTrimmingSign(page.format.p, &ellipsis.p)));
  CHECK(SUCCEEDED(layout.SetInlineObject(ellipsis.p, {3, 2})));
  auto inlineResult = fallbackRuns(ini, layout, {480, 150, 1, 8, 6});
  auto inlineRef = fallbackRuns(ini, layout, {480, 150, 1, 8, 6}, false);
  CHECK(inlineResult.stats.nativeLayout &&
        inlineResult.stats.freeTypeGlyphs == 0);
  CHECK(inlineResult.pixels == inlineRef.pixels &&
        inlineResult.pixels != reference.pixels);
  TestLayout rtl(L"مرحبا  123  שלום");
  CHECK(SUCCEEDED(
      rtl.layout->SetReadingDirection(DWRITE_READING_DIRECTION_RIGHT_TO_LEFT)));
  auto r = fallbackRuns(ini, *rtl.layout.p, {480, 70, 1, 7, 2});
  CHECK(r.stats.freeTypeGlyphs > 0 && box(r).x0 > 200);
  boundsAgree(r, fallbackRuns(ini, *rtl.layout.p, {480, 70, 1, 7, 2}, false));
  TestLayout sizes(L"Small LARGE");
  CHECK(SUCCEEDED(sizes.layout->SetFontSize(40, {6, 5})));
  ini.set(L"General", L"MaxHeight", L"30");
  auto mixed = fallbackRuns(ini, *sizes.layout.p, {480, 100, 1, 8, 6});
  CHECK(mixed.stats.nativeGlyphs == 5 && mixed.stats.freeTypeGlyphs >= 5);
  boundsAgree(mixed,
              fallbackRuns(ini, *sizes.layout.p, {480, 100, 1, 8, 6}, false));
  bool invalid = false;
  try {
    fallbackRuns(ini, layout, {16, 16, 0});
  } catch (const std::invalid_argument &) {
    invalid = true;
  }
  CHECK(invalid);
}
void testModes(Ini ini) {
  auto draw = [&](int aa) {
    ini.set(L"General", L"AntiAliasMode", std::to_wstring(aa));
    return render(ini, custom, L"Segoe UI", L"Subpixel 1/3", 19, true, 300);
  };
  auto gray = draw(0), mono = draw(-1), rgb = draw(4), bgr = draw(5);
  CHECK(gray.pixels != mono.pixels && rgb.pixels != bgr.pixels);
  for (auto c : gray.pixels)
    CHECK(GetRValue(c) == GetGValue(c) && GetGValue(c) == GetBValue(c));
  for (auto c : mono.pixels)
    CHECK(c == 0xff000000 || c == 0xffffffff);
  for (size_t i = 0; i < rgb.pixels.size(); i++) {
    auto x = rgb.pixels[i], y = bgr.pixels[i];
    CHECK(GetRValue(x) == GetBValue(y) && GetBValue(x) == GetRValue(y) &&
          GetGValue(x) == GetGValue(y));
  }
  ini.set(L"General", L"RenderWeight", L"0.65");
  CHECK(draw(4).pixels != rgb.pixels);
  ini.set(L"General", L"HintingMode", L"2");
  auto automatic = draw(2);
  CHECK(automatic.stats.freeTypeGlyphs > 0);
  ini.set(L"General", L"HintingMode", L"1");
  CHECK(draw(2).pixels != automatic.pixels);
  ini.set(L"General", L"FontSubstitutes", L"1");
  ini.set(L"FontSubstitutes", L"Segoe UI", L"Consolas");
  CHECK(
      draw(4).pixels ==
      render(ini, custom, L"Consolas", L"Subpixel 1/3", 19, true, 300).pixels);
}

int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
  auto ini = Ini::read(argv[1]);
  std::vector<std::pair<S, S>> items = {
      {L"Segoe UI", L"Windows 11   AV fi fl e\u0301   Aa Bb  123"},
      {L"Microsoft YaHei UI", L"汉字标点，永和九年。"},
      {L"Segoe UI", L"Windows 文件管理器 Aa 0123"},
      {L"Segoe UI", L"abc العربية 123 x"},
      {L"Segoe UI", L"Hello \U0001F600 你好"},
      {L"Segoe UI Variable", L"YeyeType Aa"},
      {L"Bahnschrift", L"YeyeType · 1234"}};
  int index = 0;
  for (auto &[family, text] : items) {
    TestLayout runs(text, family, 30, 692, 72);
    auto image = fallbackRuns(ini, *runs.layout.p, {700, 72, 1, 8, 6});
    auto stats = image.stats;
    auto label = "run-" + std::to_string(index++);
    std::cout << label << " faces=" << stats.faces
              << " FreeType=" << stats.freeTypeGlyphs
              << " native=" << stats.nativeGlyphs
              << " color=" << stats.colorGlyphs
              << " nativeLayout=" << stats.nativeLayout
              << " clipped=" << stats.clipped << std::endl;
    image.bmp(label + ".bmp");
    auto native =
        render(ini, Backend::DirectWrite, family, text, 30, false, 700);
    native.bmp(label + "-before.bmp");
    CHECK(!stats.nativeLayout && stats.freeTypeGlyphs > 0);
    CHECK(image.pixels != native.pixels);
    boundsAgree(image, native);
    if (index == 3)
      CHECK(stats.faces >= 2);
    if (index == 5) {
      CHECK(stats.colorGlyphs == 1 && stats.nativeGlyphs == 1);
      CHECK(std::count_if(image.pixels.begin(), image.pixels.end(),
                          [](unsigned c) {
                            return GetBValue(c) > 200 && GetRValue(c) < 90;
                          }) > 40);
    }
    CHECK(renderLayout(ini, *runs.layout.p, {700, 72, 1, 8, 6}, false).pixels ==
          native.pixels);
  }
  testModes(ini);
  testLayout(ini);
  CoUninitialize();
  return 0;
} catch (std::exception const &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
