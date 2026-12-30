// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#ifndef YY_MACTYPE_X64
#include "hook_state.hpp"
#include "inject_win.hpp"
#endif
#include "locale.hpp"
#include <tlhelp32.h>

namespace yy::processes {
using Snapshot = std::map<S, S>;

inline S restriction(HANDLE process) {
  PROCESS_PROTECTION_LEVEL_INFORMATION level{};
  PROCESS_MACHINE_INFORMATION machine{};
  PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY extension{};
  if (!process || !GetProcessInformation(process, ProcessProtectionLevelInfo,
                                         &level, sizeof level))
    return tr(L"无法查询保护状态");
  if (level.ProtectionLevel != PROTECTION_LEVEL_NONE)
    return tr(L"系统保护");
  if (!GetProcessInformation(process, ProcessMachineTypeInfo, &machine,
                             sizeof machine))
    return tr(L"无法确定架构");
#ifndef YY_MACTYPE_X64
  if (machine.ProcessMachine != IMAGE_FILE_MACHINE_ARM64)
    return tr(L"非原生 ARM64");
#endif
  if (GetProcessMitigationPolicy(process, ProcessExtensionPointDisablePolicy,
                                 &extension, sizeof extension) &&
      extension.DisableExtensionPoints)
    return tr(L"系统禁止扩展");
  return L"";
}

// Query-only snapshot for the foreground list. Searches and rule edits reuse
// this data, and no process names are written to disk unless the user adds one.
inline Snapshot snapshot() {
  struct Handle {
    HANDLE h;
    ~Handle() {
      if (h && h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
    }
  };
  Handle snap{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
  if (snap.h == INVALID_HANDLE_VALUE)
    throw std::runtime_error("Unable to list processes");
  Snapshot result;
  PROCESSENTRY32W e{sizeof e};
  if (Process32FirstW(snap.h, &e))
    do {
      auto name = key(e.szExeFile);
      if (!name.ends_with(L".exe"))
        continue;
      Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                 e.th32ProcessID)};
      auto why = restriction(process.h);
      auto [it, inserted] = result.try_emplace(name, why);
      if (!inserted && it->second != why)
        it->second = tr(L"同名进程限制不同");
    } while (Process32NextW(snap.h, &e));
  return result;
}

inline S source(unsigned mask) {
  switch (mask) {
  case 3:
    return tr(L"全局与方案");
  case 2:
    return tr(L"当前方案");
  case 1:
    return tr(L"全局");
  default:
    return {};
  }
}

// Observed FreeType activity, keyed by process name. A rule hit alone never
// counts as active rendering; only a live hook's glyph counter does.
using Live = std::map<S, long long>;
inline Live liveHooks() {
  Live out;
#ifndef YY_MACTYPE_X64
  for (const auto &host : inject::hosts()) {
    if (!host.loaded)
      continue;
    auto view = inject::StateView::open(host.pid);
    if (view.valid() && view.data->active)
      out[host.name] =
          std::max(out[host.name], static_cast<long long>(view.data->glyphs));
  }
#endif
  return out;
}

struct Row {
  S name, status, sources;
  Rule first = Rule::Unload;
  unsigned scope{};
};
inline constexpr std::array<Rule, 4> kinds{Rule::Unload, Rule::NoRender,
                                           Rule::NoSub, Rule::Include};
inline std::vector<Row> rows(const Snapshot &current, const Policy &policy,
                             int filter, S query, const Live &live = {}) {
  auto all = current;
  for (auto kind : kinds) {
    const auto &set = policy.entries(kind);
    for (const auto *layer : {&set.g, &set.p})
      for (auto &name : *layer)
        all.try_emplace(name, L"");
  }
  std::vector<Row> result;
  auto search = key(query);
  for (const auto &[name, restriction] : all) {
    auto v = policy.check(name, !restriction.empty());
    const bool eligible =
        v.action == Action::Eligible || v.action == Action::NoSub;
    if ((filter == 1 && !eligible) || (filter == 2 && eligible))
      continue;
    Row row{name, restriction, {}};
    if (v.action == Action::Skip)
      row.status = v.source ? tr(L"已排除") : tr(L"不在白名单");
    if (v.action == Action::NoRender)
      row.status = tr(L"只禁用渲染");
    if (v.action == Action::NoSub)
      row.status = tr(L"只禁用字体替换");
    if (v.action == Action::Eligible)
      row.status = policy.allowOnly ? tr(L"白名单") : tr(L"允许渲染");
    unsigned matches = 0;
    for (auto kind : kinds) {
      auto mask = policy.entries(kind).hit(name);
      if (!mask)
        continue;
      ++matches;
      if (row.sources.empty()) {
        row.first = kind;
        row.scope = mask;
      } else
        row.sources += L"   ·   ";
      row.sources += source(mask) + L" " + sectionOf(kind);
    }
    if (filter == 3 && !row.scope)
      continue;
    if (auto it = live.find(name); it != live.end() && it->second > 0)
      row.status += tr(L" · 正在使用 FreeType");
    if (!current.contains(name))
      row.status += tr(L" · 未运行");
    if (search.empty() ||
        key(name + L" " + row.status + L" " + row.sources).find(search) !=
            S::npos) {
      // Search INI names even when the status already identifies the rule.
      if (matches == 1 && v.source)
        row.sources = source(row.scope);
      result.push_back(std::move(row));
    }
  }
  return result;
}
} // namespace yy::processes
