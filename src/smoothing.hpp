// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#include <system_error>

namespace yy::desktop {
struct Settings {
  UINT enabled, type, contrast;
  bool operator==(const Settings &) const = default;
  void validate() const {
    if (enabled > 1 ||
        (type != FE_FONTSMOOTHINGSTANDARD &&
         type != FE_FONTSMOOTHINGCLEARTYPE) ||
        contrast < 1000 || contrast > 2200)
      throw std::invalid_argument("Invalid Windows font smoothing settings");
  }
  S label() const {
    if (!enabled)
      return L"字体平滑已关闭";
    if (type == FE_FONTSMOOTHINGSTANDARD)
      return L"标准平滑";
    return L"ClearType  ·  " + std::to_wstring(contrast);
  }
};
struct Windows {
  bool persist = true;
  static UINT query(UINT action) {
    UINT value = 0;
    if (!SystemParametersInfoW(action, 0, &value, 0))
      throw std::system_error(GetLastError(), std::system_category(),
                              "SystemParametersInfoW read");
    return value;
  }
  Settings read() const {
    return {query(SPI_GETFONTSMOOTHING), query(SPI_GETFONTSMOOTHINGTYPE),
            query(SPI_GETFONTSMOOTHINGCONTRAST)};
  }
  void write(UINT action, UINT value) const {
    const bool enable = action == SPI_SETFONTSMOOTHING;
    if (!SystemParametersInfoW(
            action, enable ? value : 0,
            enable ? nullptr
                   : reinterpret_cast<void *>(static_cast<UINT_PTR>(value)),
            SPIF_SENDCHANGE | (persist ? SPIF_UPDATEINIFILE : 0)))
      throw std::system_error(GetLastError(), std::system_category(),
                              "SystemParametersInfoW write");
  }
};
// Change only fields owned by this feature. Restore contrast before returning
// to standard smoothing, since Windows requires ClearType for that setting.
inline void update(auto &system, Settings target) {
  target.validate();
  auto now = system.read();
  if (now == target)
    return;
  if (!now.enabled)
    system.write(SPI_SETFONTSMOOTHING, TRUE);
  if (now.contrast != target.contrast) {
    if (now.type != FE_FONTSMOOTHINGCLEARTYPE)
      system.write(SPI_SETFONTSMOOTHINGTYPE, FE_FONTSMOOTHINGCLEARTYPE);
    system.write(SPI_SETFONTSMOOTHINGCONTRAST, target.contrast);
    now.type = FE_FONTSMOOTHINGCLEARTYPE;
  }
  if (now.type != target.type)
    system.write(SPI_SETFONTSMOOTHINGTYPE, target.type);
  if (!target.enabled)
    system.write(SPI_SETFONTSMOOTHING, FALSE);
  if (system.read() != target)
    throw std::runtime_error("Windows font settings readback failed");
}
inline void change(auto &system, Settings next) {
  const auto previous = system.read();
  previous.validate();
  next.validate();
  try {
    update(system, next);
  } catch (...) {
    update(system, previous);
    throw;
  }
}
inline void record(Ini &ini, S section, Settings x) {
  ini.set(section, L"Enabled", std::to_wstring(x.enabled));
  ini.set(section, L"Type", std::to_wstring(x.type));
  ini.set(section, L"Contrast", std::to_wstring(x.contrast));
}
inline Settings decode(const Ini &ini, S section) {
  auto get = [&](S name) {
    auto s = ini.get(section, name);
    if (s.empty() || s.size() > 4 ||
        s.find_first_not_of(L"0123456789") != S::npos)
      throw std::runtime_error("Invalid font snapshot");
    return (UINT)std::stoul(s);
  };
  Settings x{get(L"Enabled"), get(L"Type"), get(L"Contrast")};
  x.validate();
  return x;
}
struct Snapshot {
  fs::path path;
  bool available() const { return fs::is_regular_file(path); }
  void apply(auto &system, Settings target) const {
    auto current = system.read();
    current.validate();
    target.validate();
    if (current == target)
      return;
    Ini entry;
    if (available())
      entry = Ini::read(path);
    if (!available() || decode(entry, L"Last") != current)
      record(entry, L"Original", current);
    record(entry, L"Last", target);
    // Save the baseline before notifying other applications.
    entry.save(path);
    try {
      change(system, target);
    } catch (...) {
      record(entry, L"Last", current);
      entry.save(path);
      throw;
    }
  }
  bool restore(auto &system) const {
    if (!available())
      return false;
    auto entry = Ini::read(path);
    auto current = system.read();
    if (current == decode(entry, L"Original")) {
      fs::remove(path);
      return true;
    }
    if (current != decode(entry, L"Last"))
      return false;
    change(system, decode(entry, L"Original"));
    fs::remove(path);
    return true;
  }
};
} // namespace yy::desktop
