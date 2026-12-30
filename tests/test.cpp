#include "../ui/processes.hpp"
#include "calibration.hpp"
#include "loader.hpp"
#include <iostream>
#include <objbase.h>
using namespace yy;
#define REQUIRE(c)                                                             \
  if (!(c))                                                                    \
  throw std::runtime_error(#c)
int wmain(int argc, wchar_t **argv) try {

  if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
    return 2;
  REQUIRE(argc == 2);
  fs::path root = argv[1];
  auto user = fs::current_path() /
              (L"isolated-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
               std::to_wstring(GetTickCount64()));
  Controller state(root, user);
  state.setting(L"Enabled", 1);
  Client host(user);
  REQUIRE(host.refresh());
  // Two independent clients follow published state on their next draw.
  // Neither is told to refresh after the controller's atomic writes.
  {
    Client first(user), second(user);
    auto draw = [](Client &c) {
      return c.draw(Backend::Gdi, L"Segoe UI", L"Windows 11 text", 23);
    };
    auto normal = draw(first);
    REQUIRE(normal.stats.freeTypeGlyphs &&
            draw(second).pixels == normal.pixels);
    state.select(L"FT Opt.ini");
    auto shadow = draw(second);
    REQUIRE(shadow.stats.freeTypeGlyphs && shadow.pixels != normal.pixels);
    REQUIRE(draw(first).pixels == shadow.pixels);
    auto edited = state.draft;
    edited.set(L"General", L"Shadow", L"2,2,60,FF0088");
    state.edit(edited);
    REQUIRE(draw(second).pixels == shadow.pixels);
    state.save();
    REQUIRE(draw(first).pixels != shadow.pixels);
    state.setting(L"Enabled", 0);
    REQUIRE(!draw(first).stats.freeTypeGlyphs &&
            !draw(second).stats.freeTypeGlyphs);
    state.select(L"Default.ini");
    state.setting(L"Enabled", 1);
    REQUIRE(draw(first).pixels == normal.pixels &&
            draw(second).pixels == normal.pixels);
  }
  state.rule(L"YeyeTest.exe", true, true);
  REQUIRE(!host.refresh());
  REQUIRE(host.decision.source == 2);
  state.rule(L"YeyeTest.exe", true, false);
  REQUIRE(host.refresh());
  // All four sections can be edited independently and survive restart.
  const S exe = L"YeyeTest.exe";
  for (auto r : {Rule::Include, Rule::NoSub, Rule::NoRender, Rule::Unload}) {
    REQUIRE(state.rule(exe, false, true, r));
    REQUIRE(!state.rule(L"YEYETEST.EXE", false, true, r));
    REQUIRE(state.rule(exe, true, true, r));
    Controller loaded(root, user);
    REQUIRE(loaded.policy().entries(r).hit(key(exe)) == 3);
    loaded.select(L"Shell Contrast.ini");
    REQUIRE(loaded.policy().entries(r).hit(key(exe)) == 1);
    loaded.select(L"Default.ini");
  }
  state.setting(L"AllowOnly", 1);
  REQUIRE(!host.refresh() && host.decision.action == Action::Skip);
  for (bool local : {false, true})
    REQUIRE(state.rule(exe, local, false, Rule::Unload));
  REQUIRE(!host.refresh() && host.decision.action == Action::NoRender);
  for (bool local : {false, true})
    REQUIRE(state.rule(exe, local, false, Rule::NoRender));
  REQUIRE(host.refresh() && host.decision.action == Action::NoSub);
  REQUIRE(!host.profile.number(L"General", L"FontSubstitutes", 1));
  for (bool local : {false, true})
    REQUIRE(state.rule(exe, local, false, Rule::NoSub));
  REQUIRE(host.refresh() && host.decision.action == Action::Eligible &&
          host.decision.source == 3);
  for (bool local : {false, true})
    REQUIRE(state.rule(exe, local, false, Rule::Include));
  REQUIRE(!host.refresh() && host.decision.source == 0);
  REQUIRE(!state.rule(exe, true, false, Rule::Include));
  state.setting(L"AllowOnly", 0);
  REQUIRE(host.refresh());
  Ini duplicates;
  duplicates.lines = {L"[ExcludeSub]", L"YeyeTest.exe ; keep comment",
                      L"YeYetest.exe", L"[ExcludeSub]", L"YEYETEST.EXE"};
  REQUIRE(duplicates.setRule(Rule::NoSub, exe, false));
  REQUIRE(duplicates.names(L"ExcludeSub").empty());
  REQUIRE(duplicates.lines.at(1) == L"; keep comment");
  bool invalid = false;
  try {
    state.rule(L"*.exe", false, true);
  } catch (const std::invalid_argument &) {
    invalid = true;
  }
  REQUIRE(invalid);
  const auto original = state.draft;
  auto shaped = original;
  shaped.set(L"YeyeType", L"DirectWriteFreeType", L"1");
  state.edit(shaped);
  state.save();
  REQUIRE(host.refresh());
  // Even a legacy opt-in cannot reroute DirectWrite or Direct2D to FreeType.
  for (auto api : {Backend::DirectWrite, Backend::Direct2D}) {
    auto native = host.draw(api, L"Segoe UI", L"ABC", 18);
    REQUIRE(native.stats.nativeLayout && native.stats.freeTypeGlyphs == 0);
    REQUIRE(native.pixels ==
            render(original, api, L"Segoe UI", L"ABC", 18).pixels);
  }
  auto fixture = [&] {
    return host.draw(Backend::DirectWrite, L"Segoe UI", L"YeyeType 字体", 21);
  };
  REQUIRE(fixture().stats.freeTypeGlyphs == 0);
  REQUIRE(
      host.draw(Backend::Gdi, L"Segoe UI", L"ABC", 18).stats.freeTypeGlyphs ==
      3);
  state.rule(L"YeyeTest.exe", false, true);
  REQUIRE(!host.refresh() && fixture().stats.nativeLayout);
  state.rule(L"YeyeTest.exe", false, false);
  state.setting(L"Enabled", 0);
  REQUIRE(!host.refresh() && fixture().stats.freeTypeGlyphs == 0);
  state.setting(L"Enabled", 1);
  shaped.set(L"General", L"DirectWrite", L"0");
  state.edit(shaped);
  state.save();
  REQUIRE(host.refresh() && fixture().stats.nativeLayout);
  state.edit(original);
  state.save();
  REQUIRE(host.refresh());
  state.setting(L"Generation", 1);
  REQUIRE(host.refresh() && host.generation == 1);
  state.setting(L"Manual", 1);
  REQUIRE(!host.refresh());
  state.setting(L"Manual", 0);
  auto pPolicy = state.policy().unload.p;
  auto draft = state.draft;
  draft.set(L"General", L"GammaValue", L"2.2");
  state.edit(draft);
  REQUIRE(state.dirty());
  state.undo();
  REQUIRE(!state.dirty());
  state.edit(draft);
  const auto originalCount = state.choices.size();
  state.saveAs(L"Test");
  REQUIRE(state.choices.size() == originalCount + 1);
  Controller reopened(root, user);
  REQUIRE(reopened.path().filename() == L"Test.ini");
  REQUIRE(reopened.active.number(L"General", L"GammaValue", 0) == 2.2);
  reopened.select(L"Shell Contrast.ini");
  const yy::desktop::Values tested = {2200, 220, 220, 30};
  REQUIRE(yy::desktop::mapped(reopened.active) == tested);
  REQUIRE(reopened.policy().unload.p == pPolicy);
  reopened.select(L"Default.ini");
  REQUIRE(reopened.active.number(L"General", L"GammaValue", 0) == 1.5);
  reopened.setting(L"Enabled", 0);
  REQUIRE(!host.refresh());
  auto g = Ini::read(root / L"MacType.ini"),
       p = Ini::read(root / g.get(L"General", L"AlternativeFile"));
  Policy policy(g, p);
  auto n = policy.unload.g;
  REQUIRE(n.size() == 49);
  REQUIRE(policy.unload.p.size() == 24);
  n.insert(policy.unload.p.begin(), policy.unload.p.end());
  REQUIRE(n.size() == 68);
  REQUIRE(yy::processes::restriction(GetCurrentProcess()).empty());
  auto rows = yy::processes::rows({}, policy, 3, L"");
  // ExcludeSub entries are eligible for rendering and not part of the 68.
  REQUIRE(rows.size() == 72);
  for (const auto &row : rows)
    REQUIRE(row.sources == yy::processes::source(row.scope));
  REQUIRE(yy::processes::rows({}, policy, 2, L"").size() == 68);
  REQUIRE(yy::processes::rows({}, policy, 1, L"ExcludeSub").size() == 4);
  REQUIRE(yy::processes::rows({}, policy, 3, L"UnloadDll").size() == 68);
  REQUIRE(yy::processes::rows({}, policy, 3, L"全局与方案").size() == 5);
  REQUIRE(yy::processes::rows({}, policy, 3, L"EXCLUDEMODULE").empty());
  auto limited =
      yy::processes::rows({{*n.begin(), L"系统保护"}}, policy, 2, L"系统保护");
  REQUIRE(limited.size() == 1 &&
          limited[0].sources.find(L"UnloadDll") != S::npos);
  REQUIRE(
      yy::processes::rows({{L"example.exe", L""}}, policy, 1, L"example.exe")
          .size() == 1);
  for (auto &s : n) {
    REQUIRE(policy.check(s).action == Action::Skip);
    REQUIRE(Policy(g, {}).check(s).source == policy.unload.g.count(s));
  }
  auto tmp = fs::path("roundtrip.ini");
  p.lines.push_back(L"; retained");
  p.set(L"Custom", L"Test", L"中文");
  p.exclude(L"Sample.exe", true);
  p.save(tmp);
  auto q = Ini::read(tmp);
  REQUIRE(q.lines == p.lines);
  REQUIRE(Policy(g, q).check(L"SAMPLE.EXE").source == 2);
  q.exclude(L"sample.exe", false);
  q.save(tmp);
  REQUIRE(Ini::read(tmp).get(L"Custom", L"Test") == L"中文");
  REQUIRE(Ini::read("roundtrip.ini.bak").lines == p.lines);
  q.add(L"ExcludeSub", L"a.exe");
  q.add(L"ExcludeModule", L"b.exe");
  q.add(L"IncludeModule", L"a.exe");
  REQUIRE(Policy(g, q).check(L"a.exe").action == Action::NoSub);
  REQUIRE(Policy(g, q).check(L"b.exe").action == Action::NoRender);
  REQUIRE(Policy(g, q, true).check(L"c.exe").action == Action::Skip);
  REQUIRE(Policy(g, q, true).check(L"a.exe", true).action == Action::Protected);
  REQUIRE(Policy(g, q).check(L"sample.exe").action == Action::Eligible);
  std::cout << "Policy and roundtrip OK\n";
  int i = 0;
  for (auto api : {Backend::Gdi, Backend::DirectWrite, Backend::Direct2D})
    for (bool cn : {false, true}) {
      S font = cn ? L"Microsoft YaHei UI" : L"Segoe UI";
      S t = cn ? L"文件资源管理器 中文字体渲染"
               : L"YeyeType  Windows 11   0123456789";
      auto draw = [&](const Ini &x, bool active = true) {
        return render(x, api, font, t, 22, active);
      };
      auto section = api == Backend::Gdi ? L"General" : L"DirectWrite";
      auto original = draw(q, false);
      auto params = q;
      if (api != Backend::Gdi) {
        auto outline = draw(params);
        REQUIRE(outline.stats.nativeLayout && !outline.stats.freeTypeGlyphs);
        params.set(section, L"RenderingMode", L"5");
        auto symmetric = draw(params);
        // MacType maps 6 to 5 only for DirectWrite. Direct2D outline mode
        // draws geometry, so exercise gamma on the rasterized mode below.
        REQUIRE((outline.pixels == symmetric.pixels) ==
                (api == Backend::DirectWrite));
      }
      auto a = draw(params);
      a.bmp("sample" + std::to_string(i++) + ".bmp");
      auto changed = params;
      changed.set(section, L"GammaValue", L"2.2");
      auto b = draw(changed);
      REQUIRE(original.pixels != a.pixels);
      REQUIRE(a.pixels != b.pixels);
      REQUIRE(draw(params).pixels == a.pixels);
      REQUIRE(draw(changed, false).pixels == original.pixels);
      std::cout << i << " rendering OK\n";
    }
  CoUninitialize();
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
