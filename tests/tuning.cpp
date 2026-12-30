// SPDX-License-Identifier: GPL-3.0-only
#include "font_options.hpp"
#include "graphics.hpp"
#include "text_surface.hpp"
#include <iostream>
#include <set>

using namespace yy;
#define CHECK(e)                                                               \
  if (!(e))                                                                    \
  throw std::runtime_error(#e)
namespace {

const S family = L"Segoe UI", sample = L"Windows 11   AVATAR  0123   ffi";
Image draw(const Ini &ini, Backend api = Backend::Gdi, TextStyle style = {},
           int px = 24, const S &font = family) {
  auto image = render(ini, api, font, sample, px, true, 750, style);
  if (api == Backend::Gdi) {
    CHECK(image.stats.freeTypeGlyphs && !image.stats.nativeLayout);
  }
  return image;
}
Ini set(Ini p, S field, S value, S section = L"General") {
  p.set(section, field, value);
  return p;
}
size_t changed(const Image &a, const Image &b) {
  CHECK(a.width == b.width && a.height == b.height);
  size_t total = 0;
  for (size_t i = 0; i < a.pixels.size(); ++i)
    total += a.pixels[i] != b.pixels[i];
  return total;
}
void variants(const Ini &base, Backend backend) {
  const auto original = draw(base, backend);
  auto compare = [&](S field, S value, TextStyle style = {}) {
    auto other = set(base, field, value);
    auto a = draw(base, backend, style), b = draw(other, backend, style);
    auto count = changed(a, b);
    std::wcout << field << L"  " << count << std::endl;
    CHECK(count > 0);
    CHECK(!changed(a, draw(base, backend, style)));
    CHECK(!changed(
        render(base, backend, family, sample, 24, false, 750, style),
        render(other, backend, family, sample, 24, false, 750, style)));
  };
  compare(L"NormalWeight", L"-10");
  compare(L"BoldWeight", L"12", {true, false});
  compare(L"BolderMode", L"1");
  compare(L"GammaMode", L"1");
  compare(L"RenderWeight", L"1.0");
  compare(L"Contrast", L"0.75");
  compare(L"Shadow", L"2,2,50");
  compare(L"AntiAliasMode", L"6");
  compare(L"PixelLayout", L"-11,16,-11,-16,22,0");
  compare(L"LcdFilterWeight", L"8,77,86,77,8");
  for (auto [name, channel] : {std::pair{L"TextTuningR", 16},
                               {L"TextTuningG", 8},
                               {L"TextTuningB", 0}}) {
    auto b = draw(set(base, name, L"12"), backend);
    CHECK(changed(original, b));
    for (size_t i = 0; i < b.pixels.size(); ++i)
      CHECK(((original.pixels[i] ^ b.pixels[i]) & ~(0xffu << channel)) == 0);
  }
  auto gray = set(base, L"AntiAliasMode", L"0");
  CHECK(changed(draw(gray, backend),
                draw(set(gray, L"TextTuning", L"10"), backend)));
  CHECK(!changed(draw(gray, backend),
                 draw(set(gray, L"TextTuningR", L"10"), backend)));
  auto indiv = set(base, family, L",,-8,,,", L"Individual");
  CHECK(!changed(draw(indiv, backend),
                 draw(set(base, L"NormalWeight", L"-8"), backend)));
  CHECK(changed(original, draw(indiv, backend)));
  CHECK(!changed(
      original,
      draw(set(base, L"Unrelated", L",,-8,,,", L"Individual"), backend)));
  CHECK(
      !changed(original, draw(set(base, L"PixelLayout", L"9,10,11"), backend)));
  CHECK(!changed(
      original, draw(set(base, L"LcdFilterWeight", L"1,2,3,4,9999"), backend)));
  CHECK(
      !changed(original, draw(set(base, L"Shadow", L"9999999,2,1"), backend)));
  CHECK(!changed(original, draw(set(base, L"BoldWeight", L"11"), backend)));
  Ini skip = base;
  skip.add(L"Exclude", family);
  auto system = render(skip, backend, family, sample, 24, false, 750);
  auto bypass = render(skip, backend, family, sample, 24, true, 750);
  CHECK(!bypass.stats.freeTypeGlyphs);
  CHECK(!changed(bypass, system));
  CHECK(!render(set(base, L"MaxHeight", L"23"), backend, family, sample, 24)
             .stats.freeTypeGlyphs);
  CHECK(render(set(base, L"MaxHeight", L"24"), backend, family, sample, 24)
            .stats.freeTypeGlyphs);
  auto general = set(indiv, L"NormalWeight", L"2", L"General@Host.exe");
  general.set(L"Individual@host.exe", family, L",,2,,,");
  CHECK(!changed(draw(general.forApplication(L"HOST.EXE"), backend),
                 draw(set(base, L"NormalWeight", L"2"), backend)));
  general.set(L"General@Alias.exe", L"Alternative", L"host.exe");
  CHECK(!changed(draw(general.forApplication(L"Alias.exe"), backend),
                 draw(general.forApplication(L"host.exe"), backend)));
  CHECK(!changed(draw(general.forApplication(L"Other.exe"), backend),
                 draw(indiv, backend)));
  std::wcout << L"Backend " << int(backend) << L" passed" << std::endl;
}
void shadows(const Ini &ini) {
  const S raw = L"-2,3,62,000040,45,FFA080";
  auto pair = font::ShadowPair::parse(raw);
  CHECK(pair && pair->serialize() == raw);
  CHECK(pair->resolve(0).color == 0x80a0ff && pair->resolve(0).opacity == 45);
  CHECK(pair->resolve(0xffffff).color == 0x400000 &&
        pair->resolve(0xffffff).opacity == 62);
  CHECK(font::ShadowPair::parse(L"1,1,5")->serialize() == L"1,1,5");
  CHECK(font::ShadowPair::parse(L"1,1,60,0x0000ff")->resolve(0).color ==
        0xff0000);
  CHECK(!font::ShadowPair::parse(L"2,2"));
  CHECK(!font::ShadowPair::parse(L"2,2,-1"));
  CHECK(!font::ShadowPair::parse(L"2,2,25,000000,25,FFFFFF")
             ->resolve(0x7a7a7a)
             .opacity);
  auto p = set(ini, L"Shadow", raw);
  {
    auto api = Backend::Gdi;
    for (bool dark : {false, true}) {
      TextStyle style{};
      if (dark)
        std::swap(style.foreground, style.background);
      auto before = draw(ini, api, style);
      auto after = draw(p, api, style);
      CHECK(changed(before, after) > 100);
      // The selected color and opacity must agree with the corresponding
      // single-color profile on this background.
      CHECK(!changed(after,
                     draw(set(ini, L"Shadow",
                              dark ? L"-2,3,62,000040" : L"-2,3,45,FFA080"),
                          api, style)));
      CHECK(
          changed(after, draw(set(ini, L"Shadow", L"2,-3,62,000040,45,FFA080"),
                              api, style)));
      CHECK(!changed(before, draw(ini, api, style)));

      after.bmp(dark ? "shadow-dark.bmp" : "shadow-light.bmp");
    }
  }
}
void transfer(const Ini &ini) {
  TextLine style;
  style.pixelsPerDip = 2;
  auto a = renderLine(ini, style, L"Hello 世界", 450, 70, true, true);
  CHECK(a.stats.freeTypeGlyphs);
  detail::Canvas target({470, 90, 2});
  target.clear();
  target.target->BeginDraw();
  CHECK(presentLine(*target.target.p, {10, 8}, a));
  detail::ok(target.target->EndDraw());
  Image bitmap(470, 90);
  target.copy(bitmap);
  for (int y = 0; y < 70; ++y)
    for (int x = 0; x < 450; ++x)
      CHECK(bitmap.pixels[(y + 8) * 470 + x + 10] == a.pixels[y * 450 + x]);
}
} // namespace
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  detail::ok(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
  const auto ini = Ini::read(argv[1]);

  variants(ini, Backend::Gdi);
  auto linked =
      render(ini, Backend::Gdi, L"Segoe UI", L"AV 字体 Windows", 24, true, 550);
  CHECK(linked.stats.faces >= 2 && linked.stats.freeTypeGlyphs > 5);
  auto disabled = render(set(ini, L"FontLink", L"0"), Backend::Gdi, L"Segoe UI",
                         L"AV 字体 Windows", 24, true, 550);
  CHECK(disabled.stats.nativeLayout && !disabled.stats.freeTypeGlyphs);
  {
    auto api = Backend::Gdi;
    auto on =
        draw(set(ini, L"EnableKerning", L"1"), api, {}, 42, L"Times New Roman");
    auto off =
        draw(set(ini, L"EnableKerning", L"0"), api, {}, 42, L"Times New Roman");
    std::wcout << L"Kerning backend=" << int(api) << L" changed="
               << changed(on, off) << std::endl;
    CHECK(changed(on, off) > 100);
  }
  auto slant = [&](S n) {
    return render(set(ini, L"ItalicSlant", n), Backend::Gdi,
                  L"Microsoft YaHei UI", L"斜体字形", 28, true, 360,
                  {false, true});
  };
  CHECK(changed(slant(L"0"), slant(L"-4")) > 100);
  for (const auto &item :
       fs::directory_iterator(fs::path(argv[1]).parent_path())) {
    if (key(item.path().extension()) != L".ini")
      continue;
    auto p = Ini::read(item.path());
    CHECK(p.number(L"General", L"FontSubstitutes", 0) == 0);
    CHECK(draw(p).stats.freeTypeGlyphs > 0);
  }
  transfer(ini);
  shadows(ini);
  for (auto api : {Backend::DirectWrite, Backend::Direct2D}) {
    auto original = draw(ini, api);
    CHECK(original.stats.nativeLayout && !original.stats.freeTypeGlyphs);
    auto shadow = set(ini, L"Shadow", L"3,4,100,3366FF");
    shadow.set(L"General", L"NormalWeight", L"32");
    shadow.set(L"YeyeType", L"DirectWriteFreeType", L"1");
    shadow.set(L"General", L"ForceChangeFont", L"Consolas");
    CHECK(!changed(original, draw(shadow, api)));
    auto disabled = set(ini, L"DirectWrite", L"0");
    CHECK(!changed(draw(disabled, api),
                   render(ini, api, family, sample, 24, false, 750)));
    auto aliased = draw(set(ini, L"RenderingMode", L"1", L"DirectWrite"), api);
    CHECK(changed(original, aliased));
    for (auto p : aliased.pixels)
      CHECK(p == 0xff000000 || p == 0xffffffff);
    for (int i = 0; i <= 6; ++i)
      draw(set(ini, L"RenderingMode", std::to_wstring(i), L"DirectWrite"), api);
  }
  CoUninitialize();
  return 0;
} catch (std::exception const &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
