// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#include <utility>

// One small named mapping per injected process. The manager reads it to tell
// "matched a rule" apart from "actually drawing with FreeType".
namespace yy::inject {
inline constexpr DWORD stateMagic = 0x54595559; // "YYUT"
// Prefix (through profile) is frozen: older DLLs already running in other
// processes created smaller mappings with this exact layout. New fields are
// appended only, and the layout marker tells readers whether they exist.
inline constexpr LONG stateLayout = 0x33325959; // "YY23"
inline constexpr DWORD stateBytes = 256;
struct HookState {
  DWORD magic{};
  DWORD pid{};
  volatile LONG active{};
  volatile LONG generation{};
  volatile LONG64 glyphs{}; // FreeType glyphs drawn by the hooked process
  volatile LONG installed{}; // GDI inline hooks installed
  volatile LONG verdict{};   // last Action from the layered rules
  wchar_t profile[64]{};
  volatile LONG layout{};    // stateLayout when written by this version
  volatile LONG dwrite{};    // DWrite factory hooks installed
  volatile LONG params{};    // mapped rendering params handed out
  volatile LONG dwFactory{}; // DWriteCreateFactory hook installed
  volatile LONG dwCalls{};   // detour entries (diagnostics)
  volatile LONG dwQuery{};   // vtable attachment attempts
  volatile LONG dwSlots{};   // vtable slots hooked
  volatile LONG dwFailure{}; // hook engine failure code
  volatile LONG dwRuns{};    // CreateGlyphRunAnalysis detours (Factory)
  volatile LONG dwTextures{};// unused (kept for layout compatibility)
  volatile LONG masks{};     // unused
  volatile LONG maskFallback{}; // unused
  volatile LONG dwRuns2{};   // IDWriteFactory2/3 glyph-run detours
  volatile LONG coverage{};  // unused
  volatile LONG d2d{};       // D2D text hooks installed
  volatile LONG d2dSlots{};  // number of D2D vtable slots hooked
  volatile LONG d2dCalls{};  // D2D text detour entries
  volatile LONG d2dRuns{};   // unused
  volatile LONG d2dGlyphs{}; // unused
  volatile LONG d2dFallback{}; // unused
  volatile LONG d2dCtx{};    // D2D 1.1 device-context vtable hooked
  volatile LONG dwPerturb{}; // DWrite grid-fit transform perturbations
  volatile LONG d2dPerturb{}; // D2D grid-fit transform perturbations
};
static_assert(sizeof(HookState) <= stateBytes, "hook state outgrew mapping");
inline constexpr wchar_t statePrefix[] = L"Local\\YeyeType.hook.";
inline S stateName(DWORD pid) {
  return S(statePrefix) + std::to_wstring(pid);
}
struct StateView {
  HANDLE file{};
  HookState *data{};
  StateView() = default;
  StateView(const StateView &) = delete;
  StateView &operator=(const StateView &) = delete;
  StateView(StateView &&other) noexcept
      : file(std::exchange(other.file, nullptr)),
        data(std::exchange(other.data, nullptr)) {}
  StateView &operator=(StateView &&other) noexcept {
    if (this != &other) {
      if (data)
        UnmapViewOfFile(data);
      if (file)
        CloseHandle(file);
      file = std::exchange(other.file, nullptr);
      data = std::exchange(other.data, nullptr);
    }
    return *this;
  }
  static StateView create(DWORD pid) {
    StateView v;
    v.file = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                0, stateBytes, stateName(pid).c_str());
    if (v.file && GetLastError() != ERROR_ALREADY_EXISTS) {
      v.data = (HookState *)MapViewOfFile(v.file, FILE_MAP_WRITE, 0, 0,
                                          stateBytes);
      if (v.data)
        v.data->layout = stateLayout;
    }
    return v;
  }
  static StateView open(DWORD pid) {
    StateView v;
    v.file = OpenFileMappingW(FILE_MAP_READ, FALSE, stateName(pid).c_str());
    if (v.file)
      v.data = (HookState *)MapViewOfFile(v.file, FILE_MAP_READ, 0, 0,
                                          stateBytes);
    return v;
  }
  bool valid() const {
    return data && data->magic == stateMagic && data->pid != 0;
  }
  // Views are page-backed, so reading the appended fields of an older,
  // smaller mapping yields zeros rather than an access violation.
  bool extended() const { return valid() && data->layout == stateLayout; }
  ~StateView() {
    if (data)
      UnmapViewOfFile(data);
    if (file)
      CloseHandle(file);
  }
};
} // namespace yy::inject
