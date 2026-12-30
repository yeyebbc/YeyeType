// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "controller.hpp"
#include "renderer.hpp"
#include "service_state.hpp"
#include "text_surface.hpp"
#include <memory>
namespace yy {
// Explicitly linked by a cooperating host. Never opens another process.
struct Client {
private:
  // File replacement, profile selection and settings all use atomic renames
  // below this directory. Re-arm before reading so concurrent saves are seen.
  struct CloseWatch {
    void operator()(HANDLE h) const noexcept { FindCloseChangeNotification(h); }
  };
  struct Watch {
    std::unique_ptr<void, CloseWatch> signal;
    fs::path path;
    ULONGLONG nextCheck{};
    bool service{};
    Watch() = default;
    Watch(Watch &&) = default;
    Watch &operator=(Watch &&) = default;
    Watch(const Watch &) {}
    Watch &operator=(const Watch &) {
      *this = Watch{};
      return *this;
    }
    bool signaled() const {
      return signal && WaitForSingleObject(signal.get(), 0) != WAIT_TIMEOUT;
    }
    void prepare(const fs::path &dir) {
      if (dir != path)
        signal.reset();
      if (signaled() && !FindNextChangeNotification(signal.get()))
        signal.reset();
      if (!signal) {
        path = dir;
        auto h = FindFirstChangeNotificationW(
            dir.c_str(), TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                FILE_NOTIFY_CHANGE_LAST_WRITE);
        if (h != INVALID_HANDLE_VALUE)
          signal.reset(h);
      }
      nextCheck = GetTickCount64() + 1000;
      service = false;
    }
  } watch;

public:
  fs::path dir;
  Ini profile;
  Verdict decision{Action::Skip, 0};
  int generation = 0;
  unsigned long long profileSerial = 0;
  bool active = false;
  explicit Client(fs::path base = folder()) : dir(std::move(base)) {}
  // Non-const drawing methods follow the shared profile. Const callers can
  // hold a stable snapshot throughout a frame and refresh at their boundary.
  void refreshIfChanged() {
    if (watch.path != dir || watch.signaled() ||
        ((!watch.signal || watch.service) &&
         GetTickCount64() >= watch.nextCheck))
      refresh();
  }
  bool refresh() {
    active = false;
    decision = {Action::Skip, 0};
    wchar_t path[32768]{};
    if (!GetModuleFileNameW(nullptr, path, 32768))
      return false;
    PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY extension{};
    PROCESS_PROTECTION_LEVEL_INFORMATION level{};
    if (!GetProcessInformation(GetCurrentProcess(), ProcessProtectionLevelInfo,
                               &level, sizeof(level)) ||
        level.ProtectionLevel != PROTECTION_LEVEL_NONE ||
        !GetProcessMitigationPolicy(GetCurrentProcess(),
                                    ProcessExtensionPointDisablePolicy,
                                    &extension, sizeof(extension)) ||
        extension.DisableExtensionPoints) {
      decision = {Action::Protected, 0};
      return false;
    }
    try {
      watch.prepare(dir);
      auto g = Ini::read(dir / L"MacType.ini");
      watch.service = g.number(L"YeyeType", L"Manual", 0) == 2;
      if (!g.number(L"YeyeType", L"Enabled", 1) ||
          g.number(L"YeyeType", L"Manual", 0) == 1 ||
          (watch.service && !available()))
        return false;
      auto p = Ini::read(selected(dir, g)).forApplication(path);
      decision =
          Policy(g, p, g.number(L"YeyeType", L"AllowOnly", 0) != 0).check(path);
      if (decision.action != Action::Eligible &&
          decision.action != Action::NoSub)
        return false;
      if (decision.action == Action::NoSub) {
        p.set(L"General", L"FontSubstitutes", L"0");
        p.set(L"General", L"ForceChangeFont", L"");
      }
      const bool changed = !active || profile.lines != p.lines;
      profile = std::move(p);
      if (changed)
        ++profileSerial;
      generation = (int)g.number(L"YeyeType", L"Generation", 0);
      active = true;
    } catch (const std::exception &) {
      return false;
    }
    return active;
  }
  Image drawLayout(IDWriteTextLayout &layout, LayoutOptions options) const {
    return renderLayout(profile, layout, options, active);
  }
  Image drawLine(const TextLine &line, const S &text, int width, int height,
                 bool freeType = true) const {
    return renderLine(profile, line, text, width, height, active, freeType);
  }
  Image draw(Backend api, S face, S text, int px, int width = 500) const {
    return render(profile, api, std::move(face), std::move(text), px, active,
                  width);
  }
  Image drawLayout(IDWriteTextLayout &layout, LayoutOptions options) {
    refreshIfChanged();
    return static_cast<const Client &>(*this).drawLayout(layout, options);
  }
  Image drawLine(const TextLine &line, const S &text, int width, int height,
                 bool freeType = true) {
    refreshIfChanged();
    return static_cast<const Client &>(*this).drawLine(line, text, width,
                                                       height, freeType);
  }
  Image draw(Backend api, S face, S text, int px, int width = 500) {
    refreshIfChanged();
    return static_cast<const Client &>(*this).draw(api, std::move(face),
                                                   std::move(text), px, width);
  }
};
} // namespace yy
