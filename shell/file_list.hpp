// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "loader.hpp"
#include <commctrl.h>
#include <optional>

namespace yy::shell {
inline constexpr GUID classId{0xd783dd8d,
                              0xdbd1,
                              0x4f4b,
                              {0xa9, 0xb4, 0xa0, 0x11, 0x74, 0x27, 0xe1, 0xb5}};
inline constexpr auto viewKey =
    L"Software\\Classes\\CLSID\\{D783DD8D-DBD1-4F4B-A9B4-A0117427E1B5}";
inline constexpr int listId = 110, statusId = 111, comparisonId = 112,
                     pathId = 113;
inline constexpr UINT_PTR profileTimer = 114;

struct Row {
  S name;
  bool directory{};
};
struct SelectionEvents {
  virtual void selectionChanged() noexcept = 0;
  virtual void activateSelection() noexcept = 0;
};
struct Receipt {
  unsigned rows{}, glyphs{}, windows{}, nativeRows{}, failed{};
  void record(const RenderStats &paint) {
    ++rows;
    glyphs += paint.freeTypeGlyphs;
    windows += paint.nativeGlyphs;
    nativeRows += paint.nativeLayout;
  }
};

// Only used in the view created for our own namespace. The owner supplies
// the folder, the normal policy/configuration root and the parent window.
class FileList {
  SelectionEvents *events{};
  HWND frame{}, list{}, status{}, comparison{}, label{};
  HFONT font{};
  UINT dpi = 96;
  S host;
  fs::path directory;
  Client client;
  bool enabled = true, updatePending = false, limited = false,
       loadFailed = false;
  std::vector<Row> rows;
  std::vector<bool> counted;
  Receipt receipt;
  int scale(int n) const { return MulDiv(n, int(dpi), 96); }
  void updateStatus();
  bool syncProfile(bool force);
  void repaint();
  void resize();
  void measure();
  bool paint(DRAWITEMSTRUCT &item);
  void populate();
  static LRESULT CALLBACK message(HWND, UINT, WPARAM, LPARAM, UINT_PTR,
                                  DWORD_PTR);

public:
  FileList(const fs::path &folder, const fs::path &configuration,
           SelectionEvents *callbacks = nullptr);
  FileList(const FileList &) = delete;
  FileList &operator=(const FileList &) = delete;
  ~FileList();
  HRESULT create(HWND parent, RECT bounds);
  void close() noexcept;
  HWND window() const noexcept { return frame; }
  HWND items() const noexcept { return list; }
  const Receipt &stats() const noexcept { return receipt; }
  const std::vector<Row> &entries() const noexcept { return rows; }
  void refresh();
  std::optional<fs::path> selection() const;
};
bool localFolder(const fs::path &folder);
} // namespace yy::shell
