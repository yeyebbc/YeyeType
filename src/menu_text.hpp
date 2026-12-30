// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "text_surface.hpp"
#include <deque>
#include <memory>
namespace yy {
// Attach to temporary, application-owned popup menus before TrackPopupMenu.
// Keep this object alive until DestroyMenu. Windows retains the command IDs,
// submenu tracking, keyboard navigation and native accessible strings.
class MenuText {
  struct Row {
    S label;
    UINT width{}, height{};
    std::unique_ptr<Image> pixels;
    unsigned ink{}, paper{};
  };
  std::deque<Row> items;
  TextLine line;
  Ini profile;
  HFONT nativeFont{};
  int pad{}, gutter{}, rowHeight{};
  Row *find(ULONG_PTR data);

public:
  MenuText(const Ini &ini, UINT dpi);
  MenuText(const MenuText &) = delete;
  MenuText &operator=(const MenuText &) = delete;
  ~MenuText();
  void attach(HMENU menu);
  bool measure(MEASUREITEMSTRUCT &item);
  bool paint(const DRAWITEMSTRUCT &item) noexcept;
  unsigned glyphs{}, painted{};
};
} // namespace yy
