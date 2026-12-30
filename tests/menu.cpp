// SPDX-License-Identifier: GPL-3.0-only
#include "graphics.hpp"
#include "menu_text.hpp"
#include <iostream>
using namespace yy;
#define CHECK(test)                                                            \
  if (!(test))                                                                 \
  throw std::runtime_error(#test)
namespace {
struct Surface {
  HDC dc = CreateCompatibleDC(nullptr);
  HBITMAP bitmap{};
  unsigned *pixels = nullptr;
  Surface(int w, int h) {
    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof(b);
    b.biWidth = w;
    b.biHeight = -h;
    b.biPlanes = 1;
    b.biBitCount = 32;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&pixels,
                              nullptr, 0);
    CHECK(bitmap && dc && SelectObject(dc, bitmap));
  }
  ~Surface() {
    DeleteDC(dc);
    DeleteObject(bitmap);
  }
};
struct Popup {
  HMENU menu = CreatePopupMenu();
  Popup() {
    for (auto title : {L"配置文件", L"启用字体渲染", L"重新启动渲染",
                       L"打开 YeyeType", L"完全退出"})
      CHECK(AppendMenuW(
          menu, MF_STRING | (GetMenuItemCount(menu) == 1 ? MF_CHECKED : 0),
          GetMenuItemCount(menu) + 1, title));
  }
  ~Popup() { DestroyMenu(menu); }
};
Image draw(const Ini &p, UINT dpi) {
  MenuText renderer(p, dpi);
  Popup popup;
  renderer.attach(popup.menu);
  Image out(MulDiv(200, dpi, 96), MulDiv(32, dpi, 96) * 5);
  Surface surface(out.width, out.height);
  int y = 0;
  for (int i = 0; i < 5; i++) {
    MENUITEMINFOW item{sizeof(item)};
    item.fMask = MIIM_DATA | MIIM_FTYPE | MIIM_ID | MIIM_STATE;
    CHECK(GetMenuItemInfoW(popup.menu, i, TRUE, &item));
    CHECK(item.wID == UINT(i + 1));
    CHECK((item.fState & MFS_CHECKED) == (i == 1 ? MFS_CHECKED : 0));
    CHECK(item.fType & MFT_OWNERDRAW);
    MEASUREITEMSTRUCT measure{ODT_MENU, 0, item.wID, 0, 0, item.dwItemData};
    CHECK(renderer.measure(measure));
    CHECK(measure.itemHeight > 0 && measure.itemWidth > 0);
    DRAWITEMSTRUCT draw{ODT_MENU,
                        0,
                        item.wID,
                        ODA_DRAWENTIRE,
                        UINT(i == 1 ? ODS_CHECKED : 0),
                        reinterpret_cast<HWND>(popup.menu),
                        surface.dc,
                        {0, y, out.width, y + out.height / 5},
                        item.dwItemData};
    CHECK(renderer.paint(draw));
    y += out.height / 5;
  }
  GdiFlush();
  CHECK(renderer.painted == 5 && renderer.glyphs > 15);
  for (size_t i = 0; i < out.pixels.size(); ++i)
    out.pixels[i] = surface.pixels[i] | 0xff000000;
  return out;
}
MenuText *live{};
LRESULT CALLBACK proc(HWND window, UINT message, WPARAM w, LPARAM l) {
  if (message == WM_MEASUREITEM &&
      live->measure(*reinterpret_cast<MEASUREITEMSTRUCT *>(l)))
    return TRUE;
  if (message == WM_DRAWITEM &&
      live->paint(*reinterpret_cast<DRAWITEMSTRUCT *>(l)))
    return TRUE;
  if (message == WM_TIMER) {
    EndMenu();
    return 0;
  }
  return DefWindowProcW(window, message, w, l);
}
void runMenu(const Ini &p) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  WNDCLASSW wc{};
  wc.lpfnWndProc = proc;
  wc.hInstance = GetModuleHandleW(nullptr);
  wc.lpszClassName = L"YeyeMenuTest";
  CHECK(RegisterClassW(&wc));
  HWND owner = CreateWindowW(wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                             nullptr, nullptr, wc.hInstance, nullptr);
  CHECK(owner);
  Popup popup;
  MenuText renderer(p, GetDpiForWindow(owner));
  live = &renderer;
  renderer.attach(popup.menu);
  CHECK(SetTimer(owner, 5, 450, nullptr));
  TrackPopupMenu(popup.menu, TPM_NONOTIFY | TPM_RETURNCMD, 64, 64, 0, owner,
                 nullptr);
  KillTimer(owner, 5);
  DestroyWindow(owner);
  live = nullptr;
  std::cout << "Native menu painted=" << renderer.painted
            << " FreeType=" << renderer.glyphs << std::endl;
  CHECK(renderer.painted >= 5 && renderer.glyphs > 15);
}
} // namespace
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2 || argc == 3);
  detail::ok(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
  fs::path folder = fs::path(argv[1]) / L"ini";
  auto ini = Ini::read(folder / L"Default.ini");
  if (argc == 3 && S(argv[2]) == L"--popup")
    runMenu(ini);
  auto gray = Ini::read(folder / L"Clean Light Greyscale.ini");
  for (int dpi : {96, 120, 144, 192}) {
    auto a = draw(ini, dpi);
    auto b = draw(gray, dpi);
    CHECK(a.pixels != b.pixels);
    CHECK(draw(ini, dpi).pixels == a.pixels);
    for (auto c : b.pixels)
      CHECK(GetRValue(c) == GetGValue(c) && GetGValue(c) == GetBValue(c));
    if (dpi == 192) {
      a.bmp("menu-default.bmp");
      b.bmp("menu-gray.bmp");
      draw(Ini::read(folder / L"XMac.LCD.HotShift@XHei.ini"), dpi)
          .bmp("menu-dual.bmp");
    }
  }
  std::cout << "Four menu DPIs, grayscale and LCD passed" << std::endl;
  CoUninitialize();
  return 0;
} catch (std::exception const &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
