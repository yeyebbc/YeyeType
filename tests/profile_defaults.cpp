// SPDX-License-Identifier: GPL-3.0-only
#include "controller.hpp"
#include "tuning.hpp"
#include <iostream>
using namespace yy;
#define CHECK(x) if (!(x)) throw std::runtime_error(#x)
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  auto work = fs::current_path() / (L"profile-test-" + std::to_wstring(GetCurrentProcessId()) +
                                  L"-" + std::to_wstring(GetTickCount64()));
  Controller state(argv[1], work);
  state.select(L"Default.ini");
  auto policy = state.policy();
  auto all = policy.unload.g;
  CHECK(all.size() == 49 && policy.unload.p.size() == 24);
  all.insert(policy.unload.p.begin(), policy.unload.p.end());
  CHECK(all.size() == 68);
  {
    Ini rules;
    rules.lines = {L"[General]", L"FontSubstitutes=1", L"[FontSubstitutes]",
                   L"; existing", L"Arial=Old", L"ARIAL=Calibri ; keep"};
    CHECK(tuning::mappings(rules).size() == 1);
    CHECK(tuning::checkMapping(rules, {}, L" arial ", L"New") == tuning::MappingStatus::duplicate);
    CHECK(tuning::checkMapping(rules, {}, L"A", L" ") == tuning::MappingStatus::incomplete);
    CHECK(tuning::checkMapping(rules, {}, L"A", L"B;C") == tuning::MappingStatus::invalid);
    tuning::putMapping(rules, {}, L" 宋体 ", L" 微软雅黑 ");
    tuning::putMapping(rules, {}, L"Segoe UI", L"Tahoma");
    CHECK(tuning::checkMapping(rules, L"宋体", L"SEGOE UI", L"B") == tuning::MappingStatus::duplicate);
    state.edit(rules);
    tuning::putMapping(rules, L"ARIAL", L"Arial Nova", L"Georgia");
    state.edit(rules);
    state.undo();
    CHECK(font::substitute(state.draft, L"Arial") == L"Calibri");
    CHECK(rules.lines.back().ends_with(L"; keep"));
    rules.save(work / L"mappings.ini");
    auto copy = Ini::read(work / L"mappings.ini");
    CHECK(tuning::mappings(copy).size() == 3);
    CHECK(font::substitute(copy, L"Arial Nova") == L"Georgia");
    CHECK(font::substitute(copy, L"宋体") == L"微软雅黑");
    copy.eraseField(tuning::substitutions, L"宋体");
    CHECK(font::substitute(copy, L"宋体") == L"宋体");
    CHECK(font::substitute(copy, L"Segoe UI") == L"Tahoma");
    state.undo();
  }
  state.select(L"Clean Dark.ini");
  auto base = state.defaults();
  CHECK(base.number(L"General", L"NormalWeight", -1) == 0);
  state.draft.set(L"General", L"NormalWeight", L"7");
  state.draft.set(L"General", L"BoldWeight", L"5");
  state.save();
  state.renameProfile(L"Renamed");
  CHECK(state.defaults().lines == base.lines);
  state.saveAs(L"Copy");
  state.draft.set(L"General", L"NormalWeight", L"12");
  state.save();
  Controller reopened(argv[1], work);
  auto p = reopened.active;
  CHECK(reopened.defaults().number(L"General", L"NormalWeight", -1) == 7);
  tuning::resetOne(p, base, L"NormalWeight", L"General");
  CHECK(p.number(L"General", L"NormalWeight", -1) == 0);
  CHECK(p.number(L"General", L"BoldWeight", -1) == 5);
  p.set(L"DirectWrite", L"Contrast", L"2.1");
  p.set(L"General", L"Contrast", L"3.7");
  tuning::resetOne(p, base, L"Contrast", L"DirectWrite");
  CHECK(p.get(L"DirectWrite", L"Contrast") == base.get(L"DirectWrite", L"Contrast"));
  CHECK(p.get(L"General", L"Contrast") == L"3.7");
  base.set(L"General", L"Shadow", L"2,3,40,FFFF00");
  p.set(L"General", L"Shadow", L"5,7,60,ABCDEF,75,00FFFF");
  tuning::resetOne(p, base, L"Shadow", L"General");
  tuning::resetOne(p, base, L"OffsetX", L"General");
  CHECK(p.get(L"General", L"Shadow") == L"2,7,60,ABCDEF,75,00FFFF");
  base.set(L"Individual", L"Example", L"1,2,3,4,5,1");
  p.set(L"Individual", L"Example", L"0,2,9,8,7,0,extra");
  tuning::resetOne(p, base, L"BoldWeight", L"General", L"Example");
  CHECK(p.get(L"Individual", L"Example") == L"0,2,9,4,7,0,extra");
  p.set(L"FontSubstitutes", L"Example", L"Other");
  p.add(L"UnloadDll", L"keep.exe");
  tuning::reset(p, base);
  CHECK(p.get(L"Individual", L"Example") == L"1,2,3,4,5,1");
  CHECK(p.get(L"FontSubstitutes", L"Example").empty());
  CHECK(p.names(L"UnloadDll").contains(L"keep.exe"));
  CHECK(p.get(L"General", L"Name") == L"Copy");
  p.save(work / L"ini/Imported.ini");
  Controller imported(argv[1], work);
  imported.select(L"Imported.ini");
  imported.draft.set(L"General", L"NormalWeight", L"15");
  imported.save();
  CHECK(imported.defaults().lines == p.lines);
  std::cout << "Profile baselines, individual fields, shadows, mappings, 49/24/68 passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
