// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"

// Process selection for the MacType-style loader. This file is deliberately
// free of process handles so the rule layering can be tested on its own.
namespace yy::inject {
inline constexpr wchar_t hookDll[] = L"YeyeHook.dll";
inline constexpr wchar_t loaderExe[] = L"YeyeLoader.exe";
inline constexpr wchar_t stopEvent[] = L"Local\\YeyeType.loader.stop";
inline constexpr wchar_t readyEvent[] = L"Local\\YeyeType.loader.ready";
// Auto-reset: the manager signals it to ask for an immediate sweep.
inline constexpr wchar_t sweepEvent[] = L"Local\\YeyeType.loader.sweep";
// Optional tag lets tests run an isolated supervisor in the same session.
inline S eventName(const wchar_t *base, const S &tag) {
  return tag.empty() ? S(base) : S(base) + L"." + tag;
}

struct Host {
  DWORD pid{};
  S name; // lower-case executable file name
  bool native = false;
  bool restricted = false;
  bool loaded = false; // YeyeHook.dll is present in this process
};
enum class Step { None, Inject, Retire };
struct Target {
  DWORD pid{};
  S name;
  Step step = Step::None;
  Action action = Action::Skip;
  unsigned source{};
  bool native = false, restricted = false, loaded = false;
};

// Same gate as Client::refresh(): the global switch, the "manual" mode and
// the optional machine-wide service switch. A service mode requires the
// service to be running, but the loader itself stays in the user's session.
inline bool gate(const Ini &global, bool serviceAvailable) {
  const double manual = global.number(L"YeyeType", L"Manual", 0);
  return global.number(L"YeyeType", L"Enabled", 1) != 0 && manual != 1 &&
         (manual != 2 || serviceAvailable);
}

inline bool internal(const S &name) {
  return name == L"yeyetype.exe" || name == L"yeyeloader.exe" ||
         name == L"yeyeservice.exe";
}

// Decide what to do with each visible process. Eligibility is exactly the
// original MacType layering: global UnloadDll/ExcludeModule/... first, then
// the selected profile's lists, then the optional IncludeModule allow-list.
inline std::vector<Target> plan(const std::vector<Host> &hosts,
                               const Ini &global, const Ini &profile,
                               bool on) {
  const Policy policy(global, profile,
                      global.number(L"YeyeType", L"AllowOnly", 0) != 0);
  std::vector<Target> out;
  out.reserve(hosts.size());
  for (const auto &h : hosts) {
    Action action = h.restricted ? Action::Protected : Action::Skip;
    unsigned source = 0;
    bool allow = on && h.native && !h.restricted && !internal(h.name);
    if (allow) {
      auto verdict = policy.check(h.name);
      action = verdict.action;
      source = verdict.source;
      allow = action == Action::Eligible || action == Action::NoSub;
    }
    // The hook watches the profile itself. Retiring means dropping it from
    // the loader's bookkeeping; remote FreeLibrary would unload code that
    // other threads may still be executing.
    const Step step = allow && !h.loaded   ? Step::Inject
                      : !allow && h.loaded ? Step::Retire
                                           : Step::None;
    out.push_back({h.pid, h.name, step, action, source, h.native,
                   h.restricted, h.loaded});
  }
  return out;
}
} // namespace yy::inject
