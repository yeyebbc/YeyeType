// SPDX-License-Identifier: GPL-3.0-only
// A plain third-party-style GDI process. It knows nothing about YeyeType;
// the loader attaches the hook DLL from the outside.
#include <windows.h>

int wmain() {
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  BITMAPINFO info{};
  auto &b = info.bmiHeader;
  b.biSize = sizeof b;
  b.biWidth = 600;
  b.biHeight = -100;
  b.biPlanes = 1;
  b.biBitCount = 32;
  b.biCompression = BI_RGB;
  void *bits = nullptr;
  HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  HBITMAP oldBitmap = (HBITMAP)SelectObject(dc, bitmap);
  HFONT font = CreateFontW(-26, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET,
                           0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
  HFONT oldFont = (HFONT)SelectObject(dc, font);
  for (int i = 0; i < 300; ++i) {
    RECT bounds{0, 0, 600, 100};
    FillRect(dc, &bounds, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(10, 20, 30));
    ExtTextOutW(dc, 10, 20, 0, nullptr, L"Injected GDI process", 20, nullptr);
    TextOutW(dc, 10, 60, L"MacType compatible", 18);
    GdiFlush();
    Sleep(100);
  }
  SelectObject(dc, oldFont);
  DeleteObject(font);
  SelectObject(dc, oldBitmap);
  DeleteObject(bitmap);
  DeleteDC(dc);
  ReleaseDC(nullptr, screen);
  return 0;
}
