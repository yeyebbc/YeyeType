// SPDX-License-Identifier: GPL-3.0-only
#include "menu_text.hpp"
#include "font_options.hpp"
#include "graphics.hpp"
namespace yy {
namespace {
unsigned rgb(COLORREF color) { return font::swapRB(color); }
struct Dc {
  HDC handle = CreateCompatibleDC(nullptr);
  ~Dc() {
    if (handle)
      DeleteDC(handle);
  }
};
} // namespace
MenuText::MenuText(const Ini &ini, UINT dpi) : profile(ini) {
  if (dpi < 48 || dpi > 768)
    return;
  HIGHCONTRASTW hc{sizeof(hc)};
  BOOL screenReader{};
  if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) ||
      (hc.dwFlags & HCF_HIGHCONTRASTON) ||
      (SystemParametersInfoW(SPI_GETSCREENREADER, 0, &screenReader, 0) &&
       screenReader))
    return;
  NONCLIENTMETRICSW nc{sizeof(nc)};
  if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(nc), &nc, 0,
                                  dpi))
    return;
  const auto &f = nc.lfMenuFont;
  line.pixelsPerDip = dpi / 96.f;
  line.family = f.lfFaceName;
  line.em = std::abs(f.lfHeight) / line.pixelsPerDip;
  if (line.em < 4 || line.em > 128)
    return;
  line.style.bold = f.lfWeight >= FW_BOLD;
  line.style.italic = f.lfItalic != 0;
  wchar_t locale[LOCALE_NAME_MAX_LENGTH]{};
  if (GetUserDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH))
    line.locale = locale;
  line.inset = 0;
  rowHeight = std::max(MulDiv(32, dpi, 96),
                       int(std::abs(f.lfHeight)) + MulDiv(12, dpi, 96));
  gutter = MulDiv(32, dpi, 96);
  pad = MulDiv(8, dpi, 96);
  nativeFont = CreateFontIndirectW(&f);
}
MenuText::~MenuText() {
  if (nativeFont)
    DeleteObject(nativeFont);
}
MenuText::Row *MenuText::find(ULONG_PTR data) {
  for (auto &it : items)
    if (reinterpret_cast<ULONG_PTR>(&it) == data)
      return &it;
  return nullptr;
}
void MenuText::attach(HMENU menu) {
  if (!menu || !nativeFont)
    return;
  Dc dc;
  if (!dc.handle || !SelectObject(dc.handle, nativeFont))
    return;
  int count = GetMenuItemCount(menu);
  for (int i = 0; i < count; ++i) {
    MENUITEMINFOW info{sizeof(info)};
    info.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_DATA;
    if (!GetMenuItemInfoW(menu, i, TRUE, &info) || info.fType != MFT_STRING ||
        info.dwItemData || !info.cch || info.cch > 1024)
      continue;
    S title(info.cch + 1, 0);
    info.dwTypeData = title.data();
    ++info.cch;
    if (!GetMenuItemInfoW(menu, i, TRUE, &info))
      continue;
    title.resize(info.cch);
    SIZE extent{};
    if (!GetTextExtentPoint32W(dc.handle, title.c_str(), int(title.size()),
                               &extent))
      continue;
    // The OS adds the checkmark and arrow gutters to owner-drawn widths.
    UINT width = UINT(std::max(pad * 16, int(extent.cx) + pad * 4));
    if (width > 12000)
      continue;
    items.push_back({std::move(title), width, UINT(rowHeight)});
    info.fMask = MIIM_FTYPE | MIIM_DATA;
    info.fType = MFT_OWNERDRAW;
    info.dwItemData = reinterpret_cast<ULONG_PTR>(&items.back());
    if (!SetMenuItemInfoW(menu, i, TRUE, &info))
      items.pop_back();
  }
}
bool MenuText::measure(MEASUREITEMSTRUCT &item) {
  if (item.CtlType != ODT_MENU)
    return false;
  auto row = find(item.itemData);
  if (!row)
    return false;
  item.itemWidth = row->width;
  item.itemHeight = row->height;
  return true;
}
bool MenuText::paint(const DRAWITEMSTRUCT &item) noexcept {
  if (item.CtlType != ODT_MENU || !item.hDC)
    return false;
  auto row = find(item.itemData);
  if (!row)
    return false;
  auto dc = item.hDC;
  auto bounds = item.rcItem;
  bool selected = item.itemState & ODS_SELECTED;
  bool disabled = item.itemState & (ODS_GRAYED | ODS_DISABLED);
  const int bg = selected ? COLOR_HIGHLIGHT : COLOR_MENU;
  const int fg = disabled   ? COLOR_GRAYTEXT
                 : selected ? COLOR_HIGHLIGHTTEXT
                            : COLOR_MENUTEXT;
  auto ink = GetSysColor(fg), paper = GetSysColor(bg);
  int saved = SaveDC(dc);
  if (!saved)
    return false;
  FillRect(dc, &bounds, GetSysColorBrush(bg));
  RECT label = bounds;
  label.left += gutter;
  label.right -= gutter - pad;
  int width = label.right - label.left, height = label.bottom - label.top;
  bool done = false;
  try {
    if (!row->pixels || row->pixels->width != width ||
        row->pixels->height != height || row->ink != ink ||
        row->paper != paper) {
      line.foreground = rgb(ink);
      line.background = rgb(paper);
      auto pixels =
          renderLine(profile, line, row->label, width, height, true, true);
      row->pixels = std::make_unique<Image>(std::move(pixels));
      row->ink = ink;
      row->paper = paper;
    }
    done = presentLine(dc, {label.left, label.top}, *row->pixels);
    if (done) {
      glyphs += row->pixels->stats.freeTypeGlyphs;
      ++painted;
    }
  } catch (...) { /* A text failure must not strand an open popup. */
  }
  if (!done) {
    SelectObject(dc, nativeFont);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ink);
    DrawTextW(dc, row->label.c_str(), -1, &label,
              DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_SINGLELINE |
                  DT_END_ELLIPSIS);
  }
  if (item.itemState & ODS_CHECKED) {
    int x = bounds.left + gutter / 2, y = (bounds.top + bounds.bottom) / 2;
    HPEN pen = CreatePen(PS_SOLID, std::max(1, pad / 5), ink);
    if (pen) {
      auto old = SelectObject(dc, pen);
      POINT points[] = {{x - pad * 3 / 4, y},
                        {x - pad / 4, y + pad / 2},
                        {x + pad * 3 / 4, y - pad / 2}};
      Polyline(dc, points, 3);
      SelectObject(dc, old);
      DeleteObject(pen);
    }
  }
  RestoreDC(dc, saved);
  return true;
}
} // namespace yy
