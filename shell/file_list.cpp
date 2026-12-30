// SPDX-License-Identifier: GPL-3.0-only
#include "file_list.hpp"
#include <algorithm>
#include <uxtheme.h>
#include <windowsx.h>

namespace yy::shell {
namespace {
constexpr UINT updateReceipt = WM_APP + 13;
constexpr UINT notifySelection = WM_APP + 14, notifyOpen = WM_APP + 15;
constexpr size_t rowLimit = 4096;
unsigned rgb(COLORREF c) {
  return (unsigned(GetRValue(c)) << 16) | (unsigned(GetGValue(c)) << 8) |
         GetBValue(c);
}
S thisHost() {
  wchar_t image[32768]{};
  auto n = GetModuleFileNameW(nullptr, image, ARRAYSIZE(image));
  if (!n || n >= ARRAYSIZE(image))
    return L"?";
  return fs::path(image).filename().wstring();
}
HWND control(HWND parent, const wchar_t *type, const wchar_t *text, DWORD style,
             int id) {
  auto w = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0,
                           1, 1, parent, reinterpret_cast<HMENU>(INT_PTR(id)),
                           nullptr, nullptr);
  if (!w)
    throw std::system_error(GetLastError(), std::system_category(),
                            "View control unavailable");
  return w;
}
} // namespace
bool localFolder(const fs::path &input) {
  const auto path = input.lexically_normal();
  const auto root = path.root_name().wstring();
  if (!path.is_absolute() || root.size() != 2 || root[1] != L':' ||
      GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED)
    return false;
  auto part = path.root_path();
  for (const auto &name : path.relative_path()) {
    const auto text = name.wstring();
    if (text.find(L':') != S::npos ||
        (text.find(L".{") != S::npos && text.back() == L'}'))
      return false;
    part /= name;
    auto attributes = GetFileAttributesW(part.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES ||
        !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        attributes & FILE_ATTRIBUTE_REPARSE_POINT)
      return false;
  }
  return true;
}
FileList::FileList(const fs::path &folder, const fs::path &config,
                   SelectionEvents *callbacks)
    : events(callbacks), host(thisHost()), directory(folder), client(config) {}
FileList::~FileList() {
  close();
  if (font)
    DeleteObject(font);
}
void FileList::close() noexcept {
  if (frame && IsWindow(frame))
    DestroyWindow(frame);
}
HRESULT FileList::create(HWND parent, RECT rc) try {
  if (frame || !parent || !IsWindow(parent))
    return E_INVALIDARG;
  INITCOMMONCONTROLSEX init{sizeof init, ICC_LISTVIEW_CLASSES};
  if (!InitCommonControlsEx(&init))
    return CO_E_NOTINITIALIZED;
  // A plain child of the browser's view pane. Only our own frame handles
  // messages for these controls. No external window is subclassed.
  frame = CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", L"",
                          WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, rc.left,
                          rc.top, std::max<LONG>(1, rc.right - rc.left),
                          std::max<LONG>(1, rc.bottom - rc.top), parent,
                          nullptr, nullptr, nullptr);
  if (!frame)
    return HRESULT_FROM_WIN32(ERROR_WINDOW_NOT_DIALOG);
  if (!SetWindowSubclass(frame, message, 1,
                         reinterpret_cast<DWORD_PTR>(this))) {
    DestroyWindow(frame);
    frame = nullptr;
    return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
  }
  dpi = std::max(96u, GetDpiForWindow(frame));
  comparison = control(frame, WC_BUTTONW, L"FreeType",
                       BS_AUTOCHECKBOX | WS_TABSTOP, comparisonId);
  label = control(frame, WC_STATICW, directory.c_str(),
                  SS_CENTERIMAGE | SS_PATHELLIPSIS | SS_NOPREFIX, pathId);
  status = control(frame, WC_STATICW, L"",
                   SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOPREFIX, statusId);
  measure();
  refresh();
  resize();
  SetTimer(frame, profileTimer, 1000, nullptr);
  ShowWindow(frame, SW_SHOWNA);
  return S_OK;
} catch (const std::system_error &error) {
  close();
  return error.code().value() ? HRESULT_FROM_WIN32(error.code().value())
                              : E_FAIL;
} catch (...) {
  close();
  return E_FAIL;
}
void FileList::measure() {
  int prior = -1;
  if (list) {
    prior = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    DestroyWindow(list);
    list = nullptr;
  }
  NONCLIENTMETRICSW nc{sizeof nc};
  HFONT next = nullptr;
  if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof nc, &nc, 0,
                                 dpi))
    next = CreateFontIndirectW(&nc.lfMessageFont);
  if (next) {
    for (HWND w : {comparison, label, status})
      SendMessageW(w, WM_SETFONT, reinterpret_cast<WPARAM>(next), TRUE);
    if (font)
      DeleteObject(font);
    font = next;
  }
  list = control(frame, WC_LISTVIEWW, L"",
                 WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_OWNERDRAWFIXED |
                     LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS,
                 listId);
  SetWindowTheme(list, L"Explorer", nullptr);
  ListView_SetExtendedListViewStyle(list,
                                    LVS_EX_DOUBLEBUFFER | LVS_EX_FULLROWSELECT);
  if (font)
    SendMessageW(list, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
  LVCOLUMNW column{};
  column.mask = LVCF_TEXT | LVCF_WIDTH;
  column.cx = scale(320);
  column.pszText = const_cast<wchar_t *>(L"Name");
  if (ListView_InsertColumn(list, 0, &column) < 0)
    throw std::runtime_error("Column unavailable");
  populate();
  if (prior >= 0 && size_t(prior) < rows.size())
    ListView_SetItemState(list, prior, LVIS_SELECTED | LVIS_FOCUSED,
                          LVIS_SELECTED | LVIS_FOCUSED);
}
void FileList::resize() {
  if (!list)
    return;
  RECT r{};
  GetClientRect(frame, &r);
  int outer = scale(12), top = scale(44), bottom = scale(32),
      option = scale(106);
  int width = r.right;
  MoveWindow(comparison, outer, 0, option, top, TRUE);
  MoveWindow(label, option + outer, 0, std::max(0, width - outer * 2 - option),
             top, TRUE);
  MoveWindow(list, 0, top, width, std::max(1, int(r.bottom) - top - bottom),
             TRUE);
  MoveWindow(status, outer, std::max(top, int(r.bottom) - bottom),
             std::max(1, width - 2 * outer), bottom, TRUE);
  GetClientRect(list, &r);
  ListView_SetColumnWidth(list, 0, std::max(1, int(r.right) - 1));
}
void FileList::populate() {
  SendMessageW(list, WM_SETREDRAW, FALSE, 0);
  ListView_DeleteAllItems(list);
  for (size_t k = 0; k < rows.size(); ++k) {
    LVITEMW item{};
    item.mask = LVIF_TEXT;
    item.pszText = rows[k].name.data();
    item.iItem = int(k);
    ListView_InsertItem(list, &item);
  }
  SendMessageW(list, WM_SETREDRAW, TRUE, 0);
}
bool FileList::syncProfile(bool force) {
  // Only reload the view's own configuration. Never enumerate the source
  // directory or move the selection when the tray switch is changed.
  Client next(client.dir);
  next.refresh();
  if (!force && client.active == next.active &&
      client.decision.action == next.decision.action &&
      client.decision.source == next.decision.source &&
      client.generation == next.generation &&
      client.profile.lines == next.profile.lines)
    return false;
  client = std::move(next);
  bool available = client.active;
  Button_SetCheck(comparison,
                  enabled && available ? BST_CHECKED : BST_UNCHECKED);
  EnableWindow(comparison, available);
  return true;
}
void FileList::refresh() {
  std::vector<Row> result;
  limited = loadFailed = false;
  syncProfile(true);
  if (localFolder(directory)) {
    WIN32_FIND_DATAW info{};
    auto search = directory / L"*";
    struct Find {
      HANDLE h;
      ~Find() {
        if (h != INVALID_HANDLE_VALUE)
          FindClose(h);
      }
    } iter{FindFirstFileExW(search.c_str(), FindExInfoBasic, &info,
                            FindExSearchNameMatch, nullptr, 0)};
    if (iter.h == INVALID_HANDLE_VALUE)
      loadFailed = GetLastError() != ERROR_FILE_NOT_FOUND;
    else {
      do {
        if (info.dwFileAttributes &
            (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
             FILE_ATTRIBUTE_REPARSE_POINT))
          continue;
        S name = info.cFileName;
        if (name == L"." || name == L"..")
          continue;
        if (result.size() == rowLimit) {
          limited = true;
          break;
        }
        result.push_back({std::move(name), bool(info.dwFileAttributes &
                                                FILE_ATTRIBUTE_DIRECTORY)});
      } while (FindNextFileW(iter.h, &info));
      if (!limited && GetLastError() != ERROR_NO_MORE_FILES)
        loadFailed = true;
    }
  } else
    loadFailed = true;
  std::sort(result.begin(), result.end(), [](const Row &a, const Row &b) {
    if (a.directory != b.directory)
      return a.directory;
    return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) ==
           CSTR_LESS_THAN;
  });
  rows.swap(result);
  populate();
  resize();
  repaint();
}
void FileList::repaint() {
  receipt = {};
  counted.assign(rows.size(), false);
  updateStatus();
  InvalidateRect(list, nullptr, TRUE);
}
std::optional<fs::path> FileList::selection() const {
  if (!list)
    return {};
  int index = ListView_GetNextItem(list, -1, LVNI_SELECTED);
  if (index < 0 || size_t(index) >= rows.size())
    return {};
  return directory / rows[index].name;
}
void FileList::updateStatus() {
  updatePending = false;
  S text = host + L"  ·  PID " + std::to_wstring(GetCurrentProcessId());
  if (loadFailed)
    text += L"  ·  Folder unavailable";
  else if (rows.empty())
    text += L"  ·  Empty";
  else {
    text += L"  ·  FreeType " + std::to_wstring(receipt.glyphs);
    text += L"  ·  " + std::to_wstring(receipt.rows) + L" / " +
            std::to_wstring(rows.size()) + L" rows";
    if (receipt.nativeRows)
      text += L"  ·  Windows " + std::to_wstring(receipt.nativeRows);
    if (receipt.windows)
      text += L"  ·  Windows glyphs " + std::to_wstring(receipt.windows);
    if (receipt.failed)
      text += L"  ·  Fallback " + std::to_wstring(receipt.failed);
    if (limited)
      text += L"  ·  First 4096";
    if (!client.active)
      text += L"  ·  Inactive";
  }
  SetWindowTextW(status, text.c_str());
}
bool FileList::paint(DRAWITEMSTRUCT &item) {
  if (item.hwndItem != list || item.itemID >= rows.size() || !item.hDC)
    return false;
  auto r = item.rcItem;
  const auto &name = rows[item.itemID].name;
  bool selected = item.itemState & ODS_SELECTED;
  auto background = GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW);
  auto foreground =
      GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
  auto w = int(r.right - r.left), h = int(r.bottom - r.top);
  if (w <= 0 || h <= 0)
    return false;
  RenderStats measured{};
  bool shown = false;
  try {
    TextLine style;
    style.pixelsPerDip = dpi / 96.f;
    style.foreground = rgb(foreground);
    style.background = rgb(background);
    style.inset = 12;
    style.em = 14;
    auto line = client.drawLine(style, name, w, h, enabled);
    shown = presentLine(item.hDC, {r.left, r.top}, line);
    if (shown)
      measured = line.stats;
  } catch (...) {
  }
  if (!shown) {
    auto state = SaveDC(item.hDC);
    if (font)
      SelectObject(item.hDC, font);
    SetTextColor(item.hDC, foreground);
    SetBkMode(item.hDC, TRANSPARENT);
    FillRect(item.hDC, &r,
             GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    r.left += scale(12);
    DrawTextW(item.hDC, name.c_str(), int(name.size()), &r,
              DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER | DT_END_ELLIPSIS);
    if (state)
      RestoreDC(item.hDC, state);
    measured.nativeLayout = true;
  }
  if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT))
    DrawFocusRect(item.hDC, &item.rcItem);
  // Each item is counted at most once between refreshes. Failed transfers
  // are never attributed to FreeType, even when rasterization succeeded.
  if (item.itemID < counted.size() && !counted[item.itemID]) {
    counted[item.itemID] = true;
    receipt.record(measured);
    if (!shown)
      ++receipt.failed;
    if (!updatePending)
      updatePending = PostMessageW(frame, updateReceipt, 0, 0) != FALSE;
  }
  return true;
}
LRESULT CALLBACK FileList::message(HWND h, UINT msg, WPARAM w, LPARAM l,
                                   UINT_PTR id, DWORD_PTR ptr) {
  auto &self = *reinterpret_cast<FileList *>(ptr);
  try {
    switch (msg) {
    case WM_NCDESTROY:
      KillTimer(h, profileTimer);
      RemoveWindowSubclass(h, message, id);
      self.frame = self.list = self.status = self.comparison = self.label =
          nullptr;
      return DefSubclassProc(h, msg, w, l);
    case WM_SETTEXT:
      // STATIC otherwise paints its new caption synchronously on WM_SETTEXT,
      // even when we supply the complete WM_PAINT implementation.
      return DefWindowProcW(h, msg, w, l);
    case WM_TIMER:
      if (w == profileTimer && self.list && self.syncProfile(false))
        self.repaint();
      return 0;
    case WM_PAINT: {
      // File dialogs set the accessible name of the host to "ShellView".
      // The host is a container, so only the children should paint labels.
      PAINTSTRUCT paint{};
      HDC dc = BeginPaint(h, &paint);
      if (dc)
        FillRect(dc, &paint.rcPaint, GetSysColorBrush(COLOR_WINDOW));
      EndPaint(h, &paint);
      return 0;
    }
    case WM_PRINTCLIENT:
    case WM_ERASEBKGND: {
      RECT r{};
      GetClientRect(h, &r);
      FillRect(reinterpret_cast<HDC>(w), &r, GetSysColorBrush(COLOR_WINDOW));
      return TRUE;
    }
    case WM_CTLCOLORBTN:
    case WM_CTLCOLORSTATIC:
      SetTextColor(reinterpret_cast<HDC>(w), GetSysColor(COLOR_WINDOWTEXT));
      SetBkColor(reinterpret_cast<HDC>(w), GetSysColor(COLOR_WINDOW));
      return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_WINDOW));
    case WM_SIZE:
      self.resize();
      return 0;
    case WM_SETFOCUS:
      if (self.list)
        SetFocus(self.list);
      return 0;
    case WM_MEASUREITEM:
      if (w == listId) {
        reinterpret_cast<MEASUREITEMSTRUCT *>(l)->itemHeight = self.scale(30);
        return TRUE;
      }
      break;
    case WM_DRAWITEM:
      if (w == listId && l)
        return self.paint(*reinterpret_cast<DRAWITEMSTRUCT *>(l));
      break;
    case WM_DPICHANGED_AFTERPARENT:
      self.dpi = std::max(96u, GetDpiForWindow(h));
      self.measure();
      self.resize();
      self.repaint();
      return 0;
    case WM_SYSCOLORCHANGE:
      if (self.list)
        self.repaint();
      break;
    case WM_COMMAND:
      if (LOWORD(w) == comparisonId && HIWORD(w) == BN_CLICKED &&
          reinterpret_cast<HWND>(l) == self.comparison) {
        self.enabled = Button_GetCheck(self.comparison) == BST_CHECKED;
        self.repaint();
        return 0;
      }
      break;
    case WM_NOTIFY:
      if (self.events && w == listId && l &&
          reinterpret_cast<NMHDR *>(l)->hwndFrom == self.list) {
        const auto code = reinterpret_cast<NMHDR *>(l)->code;
        if (code == LVN_ITEMCHANGED) {
          const auto item = reinterpret_cast<NMLISTVIEW *>(l);
          if ((item->uOldState ^ item->uNewState) & LVIS_SELECTED)
            PostMessageW(h, notifySelection, 0, 0);
        }
        if (code == LVN_ITEMACTIVATE)
          PostMessageW(h, notifyOpen, 0, 0);
      }
      if (w == listId && l &&
          reinterpret_cast<NMHDR *>(l)->code == LVN_KEYDOWN &&
          reinterpret_cast<NMLVKEYDOWN *>(l)->wVKey == VK_F5) {
        self.refresh();
        return 0;
      }
      break;
    case notifySelection:
      if (self.events)
        self.events->selectionChanged();
      return 0;
    case notifyOpen:
      if (self.events)
        self.events->activateSelection();
      return 0;
    case updateReceipt:
      self.updateStatus();
      return 0;
    }
  } catch (...) {
    if (self.status)
      SetWindowTextW(self.status, L"YeyeType · Unable to display this folder");
    return 0;
  }
  return DefSubclassProc(h, msg, w, l);
}
} // namespace yy::shell
