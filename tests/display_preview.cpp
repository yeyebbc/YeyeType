// SPDX-License-Identifier: GPL-3.0-only
// A non-mutating counterpart to DesktopProbe --display-test.
#include "calibration.hpp"
#include <iostream>
#include <objbase.h>
using namespace yy;

int countDiff(const Image &a, const Image &b) {
  int changed = 0;
  for (size_t i = 0; i < a.pixels.size(); ++i)
    changed += a.pixels[i] != b.pixels[i];
  return changed;
}
void require(bool condition, const char *reason) {
  if (!condition)
    throw std::runtime_error(reason);
}
int wmain(int argc, wchar_t **argv) try {
  require(argc == 2 || argc == 4,
          "expected INI and optional before / applied .bgra files");
  require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)), "COM init");
  Ini profile = Ini::read(argv[1]);
  std::ifstream before, applied;
  if (argc == 4) {
    before.open(fs::path(argv[2]), std::ios::binary);
    applied.open(fs::path(argv[3]), std::ios::binary);
  }
  bool matches = true;
  for (auto api : {Backend::DirectWrite, Backend::Direct2D})
    for (bool han : {false, true}) {
      S font = han ? L"Microsoft YaHei UI" : L"Segoe UI";
      S text = han ? L"文件资源管理器 开始菜单 记事本"
                   : L"Windows Explorer  Start  Notepad";
      auto draw = [&](const Ini &ini, bool active = true) {
        return desktop::previewDisplay(ini, api, font, text, 17, active);
      };
      auto base = draw(profile, false), target = draw(profile);
      auto appOnly = profile;
      appOnly.set(L"General", L"FontSubstitutes", L"1");
      appOnly.set(L"FontSubstitutes", font, L"Times New Roman");
      appOnly.set(L"General", L"HintingMode", L"3");
      appOnly.set(L"DirectWrite", L"RenderingMode", L"1");
      require(target.pixels == draw(appOnly).pixels,
              "app-only settings leaked");
      appOnly.set(L"General", L"DirectWrite", L"0");
      require(base.pixels == draw(appOnly).pixels,
              "disabled display preview differed");
      auto other = profile;
      other.set(L"DirectWrite", L"GammaValue",
                desktop::mapped(profile)[0] >= 1600 ? L"1.0" : L"2.2");
      require(draw(other).pixels != target.pixels,
              "gamma didn't affect the sample");
      require(draw(profile, false).pixels == base.pixels, "baseline changed");
      require(base.stats.nativeLayout && target.stats.nativeLayout,
              "expected Windows rendering");
      auto name = std::string(api == Backend::DirectWrite ? "DWrite" : "D2D") +
                  (han ? "-CJK" : "-Latin");
      target.bmp("proposed-" + name + ".bmp");
      base.bmp("current-" + name + ".bmp");
      std::cout << name << " preview delta=" << countDiff(base, target);
      if (argc == 4) {
        auto diff = [](std::ifstream &in, const Image &image) {
          Image expected(image.width, image.height);
          if (!in.read((char *)expected.pixels.data(),
                       expected.pixels.size() * 4))
            throw std::runtime_error("Invalid reference data");
          return countDiff(image, expected);
        };
        int old = diff(before, base), now = diff(applied, target);
        std::cout << " baseline mismatch=" << old
                  << " proposal mismatch=" << now;
        matches &= !old && !now;
      }
      std::cout << std::endl;
    }
  CoUninitialize();
  return matches ? 0 : 1;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 2;
}
