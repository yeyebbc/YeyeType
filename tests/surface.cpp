// SPDX-License-Identifier: GPL-3.0-only
#include "file_list.hpp"
#include <iostream>
#include <objbase.h>

#define CHECK(expr)                                                            \
  if (!(expr))                                                                 \
  throw std::runtime_error(#expr)
using namespace yy;

struct DIB {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bmp{};
  unsigned *data{};
  DIB(int w, int h) {
    BITMAPINFO info{};
    auto &header = info.bmiHeader;
    header.biSize = sizeof header;
    header.biPlanes = 1;
    header.biWidth = w;
    header.biHeight = -h;
    header.biBitCount = 32;
    bmp =
        CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&data, nullptr, 0);
    CHECK(bmp && dc && data);
    CHECK(SelectObject(dc, bmp));
  }
  ~DIB() {
    DeleteDC(dc);
    DeleteObject(bmp);
  }
};
void testHost(Controller &controller) {
  const auto &dir = controller.dir;
  const auto path = dir / L"Files";
  fs::create_directories(path);
  for (auto file :
       {L"YeyeType 0123456789.txt", L"字体渲染效果.txt", L"Windows 11.txt"})
    std::ofstream(path / file) << "test";
  auto parent = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC",
                                L"YeyeType local test", WS_POPUP, 0, 0, 1280,
                                720, nullptr, nullptr, nullptr, nullptr);
  CHECK(parent);
  for (int iteration = 0; iteration < 4; ++iteration) {
    shell::FileList panel(path, dir);
    auto made = panel.create(parent, {0, 0, 1280, 720});
    if (FAILED(made))
      std::cerr << "Create result: " << std::hex << made << std::endl;
    CHECK(SUCCEEDED(made));
    CHECK(panel.entries().size() == 3);
    CHECK(ListView_GetItemCount(panel.items()) == 3);
    SetWindowTextW(panel.window(), L"ShellView");
    DIB background(1280, 720);
    SendMessageW(panel.window(), WM_PRINTCLIENT, (WPARAM)background.dc,
                 PRF_CLIENT);
    GdiFlush();
    for (int y = 0; y < 18; ++y)
      for (int x = 1; x < 80; ++x)
        CHECK(background.data[y * 1280 + x] == background.data[0]);
    auto paint = [&]() {
      DIB dib(1280, 720);
      SendMessageW(panel.items(), WM_PRINTCLIENT, (WPARAM)dib.dc,
                   PRF_CLIENT | PRF_ERASEBKGND);
      GdiFlush();
      return std::vector<unsigned>(dib.data, dib.data + 1280 * 720);
    };
    auto a = paint();
    auto first = panel.stats();
    CHECK(first.rows == 3 && first.glyphs > 0 && !first.nativeRows &&
          !first.failed);
    CHECK(paint() == a && panel.stats().glyphs == first.glyphs);
    SendDlgItemMessageW(panel.window(), shell::comparisonId, BM_CLICK, 0, 0);
    auto b = paint();
    CHECK(b != a && panel.stats().glyphs == 0 && panel.stats().nativeRows == 3);
    SendDlgItemMessageW(panel.window(), shell::comparisonId, BM_CLICK, 0, 0);
    CHECK(paint() == a);
    ListView_SetItemState(panel.items(), 1, LVIS_SELECTED, LVIS_SELECTED);
    auto selected = panel.selection();
    CHECK(selected.has_value());
    auto sync = [&](bool expected) {
      SendMessageW(panel.window(), WM_TIMER, shell::profileTimer, 0);
      paint();
      CHECK(panel.selection() == selected);
      CHECK((panel.stats().glyphs != 0) == expected);
      CHECK(!!IsWindowEnabled(
                GetDlgItem(panel.window(), shell::comparisonId)) == expected);
    };
    controller.setting(L"Enabled", 0);
    sync(false);
    controller.setting(L"Enabled", 1);
    sync(true);
    controller.rule(L"SurfaceTest.exe", false, true);
    sync(false);
    controller.rule(L"SurfaceTest.exe", false, false);
    sync(true);
    std::cout << "Frame " << iteration << " FT glyphs=" << panel.stats().glyphs
              << std::endl;
    if (iteration % 2)
      DestroyWindow(panel.window());
    else
      panel.close();
    CHECK(!panel.window());
  }
  DestroyWindow(parent);
}
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc >= 2 &&
        SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
  auto dir = fs::current_path() /
             (L"surface-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
              std::to_wstring(GetTickCount64()));
  Controller state(argv[1], dir);
  Client c(dir);
  CHECK(c.refresh());
  const S text = L"Windows 11 字体 0123";
  for (float scale : {1.f, 1.25f, 1.5f, 2.f}) {
    TextLine line;
    line.pixelsPerDip = scale;
    int x = int(420 * scale), y = int(32 * scale);
    auto a = c.drawLine(line, text, x, y);
    auto b = c.drawLine(line, text, x, y, false);
    CHECK(a.stats.freeTypeGlyphs > 0 && !a.stats.nativeLayout &&
          !a.stats.clipped);
    CHECK(b.stats.nativeLayout && b.pixels != a.pixels);
    CHECK(c.drawLine(line, text, x, y).pixels == a.pixels);
    DIB bitmap(x + 12, y + 12);
    CHECK(presentLine(bitmap.dc, {6, 6}, a));
    GdiFlush();
    for (int row = 0; row < y; ++row)
      for (int col = 0; col < x; ++col)
        CHECK((bitmap.data[(row + 6) * (x + 12) + col + 6] & 0xffffff) ==
              (a.pixels[row * x + col] & 0xffffff));
    line.foreground = 0xffffff;
    line.background = 0x19385a;
    auto white = c.drawLine(line, text, x, y);
    CHECK(white.pixels.front() == 0xff19385a && white.stats.freeTypeGlyphs > 0);
  }
  state.rule(L"SurfaceTest.exe", true, true);
  CHECK(!c.refresh() && c.decision.source == 2);
  CHECK(c.drawLine({}, text, 400, 32).stats.nativeLayout);
  state.rule(L"SurfaceTest.exe", true, false);
  CHECK(c.refresh());
  if (argc == 3 && S(argv[2]) == L"--test-view")
    testHost(state);
  std::cout << "Opaque row and pixel transfer tests passed\n";
  CoUninitialize();
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
