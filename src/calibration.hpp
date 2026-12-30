// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "renderer.hpp"
#include <array>
#include <system_error>
namespace yy::desktop {
// Compare two Windows text samples without writing any display or GDI values.
// Only the four fields updated by Calibration are varied for the proposal.
Image previewDisplay(const Ini &profile, Backend api, S family, S text, int px,
                     bool proposed, int width = 500,
                     HMONITOR monitor = nullptr);

inline S screen(HWND window = nullptr) {
  MONITORINFOEXW m{};
  m.cbSize = sizeof m;
  auto monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)
                        : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
  if (!GetMonitorInfoW(monitor, &m))
    throw std::runtime_error("Monitor not found");
  S id = fs::path(m.szDevice).filename().wstring();
  if (!id.starts_with(L"DISPLAY") || id.size() <= 7 ||
      id.find_first_not_of(L"0123456789", 7) != S::npos)
    throw std::runtime_error("Unsupported display identifier");
  return id;
}
constexpr DWORD absent = 0xffffffff;
constexpr std::array<const wchar_t *, 4> props = {
    L"GammaLevel", L"EnhancedContrastLevel", L"GrayscaleEnhancedContrastLevel",
    L"ClearTypeLevel"};
using Values = std::array<DWORD, 4>;
inline Values mapped(const Ini &profile) {
  auto value = [&](S key, double fallback, double max, int scale) {
    return DWORD(std::lround(
        std::clamp(profile.number(L"DirectWrite", key, fallback), 0., max) *
        scale));
  };
  double g = profile.number(L"General", L"GammaValue", 1.);
  double gamma = g * g > 1.3 ? g * g / 2 : .7;
  auto contrast = value(L"Contrast", 1, 4, 100);
  auto aa = profile.number(L"General", L"AntiAliasMode", 4);
  return {std::max<DWORD>(1000, value(L"GammaValue", gamma, 2.2, 1000)),
          contrast, contrast,
          aa >= 2 && aa <= 5 ? value(L"ClearTypeLevel", 1, 1, 100) : 0};
}
struct UserDisplay {
  S id;
  S keyPath() const { return L"Software\\Microsoft\\Avalon.Graphics\\" + id; }
  Values read() const {
    Values v{};
    for (size_t i = 0; i < v.size(); ++i) {
      DWORD n = sizeof(DWORD);
      auto status = RegGetValueW(HKEY_CURRENT_USER, keyPath().c_str(), props[i],
                                 RRF_RT_REG_DWORD, nullptr, &v[i], &n);
      if (status == ERROR_FILE_NOT_FOUND || status == ERROR_PATH_NOT_FOUND)
        v[i] = absent;
      else if (status != ERROR_SUCCESS)
        throw std::system_error(status, std::system_category(), "Display read");
    }
    return v;
  }
  void put(size_t index, DWORD val) const {
    auto status =
        val == absent
            ? RegDeleteKeyValueW(HKEY_CURRENT_USER, keyPath().c_str(),
                                 props[index])
            : RegSetKeyValueW(HKEY_CURRENT_USER, keyPath().c_str(),
                              props[index], REG_DWORD, &val, sizeof val);
    if (status != ERROR_SUCCESS &&
        !(val == absent && status == ERROR_FILE_NOT_FOUND))
      throw std::system_error(status, std::system_category(), "Display write");
  }
  void notify() const {
    DWORD_PTR result{};
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETFONTSMOOTHING,
                        reinterpret_cast<LPARAM>(L"Control Panel\\Desktop"),
                        SMTO_ABORTIFHUNG | SMTO_BLOCK, 150, &result);
  }
};
inline void encodeFields(Ini &file, S section, const Values &values) {
  for (size_t i = 0; i < props.size(); i++)
    file.set(section, props[i],
             values[i] == absent ? L"-" : std::to_wstring(values[i]));
}
inline Values decodeFields(const Ini &file, S section) {
  Values v{};
  for (size_t i = 0; i < v.size(); i++) {
    auto s = file.get(section, props[i]);
    if (s == L"-") {
      v[i] = absent;
      continue;
    }
    if (s.empty() || s.size() > 5 ||
        s.find_first_not_of(L"0123456789") != S::npos)
      throw std::runtime_error("Corrupt display snapshot");
    v[i] = std::stoul(s);
    if ((i == 0 && v[i] > 2200) || (i == 3 && v[i] > 100) ||
        (i > 0 && i < 3 && v[i] > 1000))
      throw std::runtime_error("Out of range");
  }
  return v;
}
// Save both endpoints before the first write. A partial update can be recovered
// without overwriting a later calibration made outside the application.
struct Calibration {
  fs::path path;
  bool available() const { return fs::is_regular_file(path); }
  static void commit(auto &device, Values old, Values next) {
    try {
      for (size_t i = 0; i < props.size(); i++)
        if (old[i] != next[i])
          device.put(i, next[i]);
      if (device.read() != next)
        throw std::runtime_error("Calibration readback mismatch");
    } catch (...) {
      auto now = device.read();
      for (size_t i = 0; i < props.size(); i++)
        if (now[i] != old[i] && now[i] == next[i])
          device.put(i, old[i]);
      throw;
    }
    device.notify();
  }
  void apply(auto &device, Values next) const {
    auto current = device.read();
    if (next == current)
      return;
    auto original = current;
    if (available()) {
      auto entry = Ini::read(path);
      if (decodeFields(entry, L"Last") == current)
        original = decodeFields(entry, L"Original");
    }
    Ini file;
    encodeFields(file, L"Original", original);
    encodeFields(file, L"Last", next);
    decodeFields(file, L"Original");
    decodeFields(file, L"Last");
    file.save(path);
    try {
      commit(device, current, next);
    } catch (...) {
      encodeFields(file, L"Last", current);
      file.save(path);
      throw;
    }
  }
  bool restore(auto &device) const {
    if (!available())
      return false;
    auto file = Ini::read(path);
    auto last = decodeFields(file, L"Last"),
         original = decodeFields(file, L"Original"), cur = device.read();
    for (size_t i = 0; i < props.size(); i++)
      if (cur[i] != last[i] && cur[i] != original[i])
        return false;
    commit(device, cur, original);
    fs::remove(path);
    return true;
  }
};
} // namespace yy::desktop
