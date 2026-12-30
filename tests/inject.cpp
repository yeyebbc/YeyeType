// SPDX-License-Identifier: GPL-3.0-only
#include "inject.hpp"
#include <iostream>
using namespace yy;
using namespace yy::inject;
#define CHECK(expr)                                                            \
  if (!(expr))                                                                 \
    throw std::runtime_error(#expr)

namespace {
Target find(const std::vector<Target> &targets, const S &name) {
  for (const auto &t : targets)
    if (t.name == name)
      return t;
  throw std::runtime_error("Missing target");
}
Host host(DWORD pid, const wchar_t *name, bool loaded = false) {
  return Host{pid, name, true, false, loaded};
}
} // namespace

int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  const fs::path seed = argv[1];
  const Ini global = Ini::read(seed / L"MacType.ini");
  const Ini profile = Ini::read(seed / L"ini" / L"Default.ini");

  // Original MacType layering is untouched by the loader.
  Policy policy(global, profile);
  auto names = policy.unload.g;
  CHECK(names.size() == 49);
  CHECK(policy.unload.p.size() == 24);
  names.insert(policy.unload.p.begin(), policy.unload.p.end());
  CHECK(names.size() == 68);

  CHECK(eventName(stopEvent, {}) == S(stopEvent));
  CHECK(eventName(stopEvent, L"isolated") == S(stopEvent) + L".isolated");

  // Load-mode gate. Enabled defaults to on when the key is absent, so simply
  // launching the manager enables global injection.
  Ini g = global;
  CHECK(gate(Ini{}, false));
  CHECK(gate(g, false));
  g.set(L"YeyeType", L"Enabled", L"0");
  CHECK(!gate(g, false));
  g.set(L"YeyeType", L"Enabled", L"1");
  g.set(L"YeyeType", L"Manual", L"1");
  CHECK(!gate(g, false));
  g.set(L"YeyeType", L"Manual", L"2");
  CHECK(!gate(g, false) && gate(g, true));

  std::vector<Host> hosts = {
      host(100, L"notepad.exe"),
      host(101, L"dwm.exe"),                 // global UnloadDll
      host(102, L"yeyetype.exe"),           // manager
      host(103, L"yeyeloader.exe"),         // supervisor
      host(104, L"searchindexer.exe"),      // global exclusion
      host(105, L"msedge.exe", true),       // already attached
      host(106, L"node.exe", true),         // attached but now excluded
      host(107, L"sample.exe"),             // for allow-list test
  };
  auto targets = plan(hosts, global, profile, true);
  CHECK(targets.size() == hosts.size());
  CHECK(find(targets, L"notepad.exe").step == Step::Inject);
  CHECK(find(targets, L"notepad.exe").action == Action::Eligible);
  CHECK(find(targets, L"dwm.exe").step == Step::None &&
        find(targets, L"dwm.exe").action == Action::Skip);
  CHECK(find(targets, L"yeyetype.exe").step == Step::None);
  CHECK(find(targets, L"yeyeloader.exe").step == Step::None);
  CHECK(find(targets, L"searchindexer.exe").step == Step::None);
  CHECK(find(targets, L"msedge.exe").step == Step::None); // no double inject
  CHECK(find(targets, L"node.exe").step == Step::Retire);
  CHECK(find(targets, L"sample.exe").step == Step::Inject);

  // Disabled, protected, non-native and already loaded hosts.
  auto off = plan(hosts, global, profile, false);
  CHECK(find(off, L"notepad.exe").step == Step::None);
  CHECK(find(off, L"msedge.exe").step == Step::Retire);
  CHECK(find(off, L"node.exe").step == Step::Retire);
  std::vector<Host> guarded = {
      {200, L"notepad.exe", true, true, false},
      {201, L"notepad.exe", false, false, false},
      {202, L"notepad.exe", true, false, true},
  };
  auto limited = plan(guarded, global, profile, true);
  CHECK(limited[0].step == Step::None &&
        limited[0].action == Action::Protected);
  CHECK(limited[1].step == Step::None);
  CHECK(limited[2].step == Step::None);

  // AllowOnly keeps the original IncludeModule semantics.
  Ini whitelist = global;
  whitelist.set(L"YeyeType", L"AllowOnly", L"1");
  whitelist.add(L"IncludeModule", L"sample.exe");
  whitelist.add(L"IncludeModule", L"searchindexer.exe"); // also blacklisted
  whitelist.add(L"IncludeModule", L"dwm.exe");           // global UnloadDll
  Ini listProfile = profile;
  listProfile.add(L"IncludeModule", L"notepad.exe");
  auto allowed = plan(hosts, whitelist, listProfile, true);
  CHECK(find(allowed, L"sample.exe").step == Step::Inject);
  CHECK(find(allowed, L"sample.exe").source == 1);
  CHECK(find(allowed, L"notepad.exe").step == Step::Inject &&
        find(allowed, L"notepad.exe").source == 2);
  CHECK(find(allowed, L"msedge.exe").step == Step::Retire);
  // The blacklists win over a matching allow-list entry: UnloadDll and
  // ExcludeModule both veto a process included by AllowOnly/IncludeModule.
  CHECK(find(allowed, L"searchindexer.exe").step == Step::None &&
        find(allowed, L"searchindexer.exe").action == Action::Skip);
  CHECK(find(allowed, L"dwm.exe").step == Step::None &&
        find(allowed, L"dwm.exe").action == Action::Skip);
  auto blocked = listProfile;
  blocked.add(L"ExcludeModule", L"notepad.exe");
  auto filtered = plan(hosts, whitelist, blocked, true);
  CHECK(find(filtered, L"notepad.exe").step == Step::None &&
        find(filtered, L"notepad.exe").action == Action::NoRender);

  // The layering of a real profile exclusion is visible in the verdict.
  auto noSub = profile.names(L"ExcludeSub");
  CHECK(noSub.size() == 4);
  std::vector<Host> one{host(300, noSub.begin()->c_str())};
  auto hit = plan(one, global, profile, true);
  CHECK(hit[0].step == Step::Inject && hit[0].action == Action::NoSub);

  std::cout << "Injection gate and process plan tests passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << "InjectTest failed: " << e.what() << "\n";
  return 1;
}
