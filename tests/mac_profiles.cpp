// SPDX-License-Identifier: GPL-3.0-only
#include "controller.hpp"
#include <iostream>
using namespace yy;
#define CHECK(expr) if (!(expr)) throw std::runtime_error(#expr)
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2 || argc == 3);
  auto work = fs::current_path() / (L"mac-profile-" + std::to_wstring(GetCurrentProcessId()) +
                                   L"-" + std::to_wstring(GetTickCount64()));
  auto user = work / L"manager", mac = work / L"MacType";
  fs::create_directories(mac);
  fs::copy(argv[1], mac, fs::copy_options::recursive);
  auto main = mac / L"MacType.ini";
  CHECK(mac::detect({work / L"missing"}).plan==mac::Plan::Install);
  CHECK(mac::detect({mac}).plan==mac::Plan::Repair);
  if (argc==3) {
    auto package=fs::path(argv[2]);
    CHECK(mac::x64Library(package/L"MacType64.dll"));
    CHECK(!mac::x64Library(package/L"MacWiz.exe"));
    auto custom=work/L"非默认位置";
    fs::create_directories(custom/L"ini");
    for(auto file:{L"MacWiz.exe",L"MacType64.dll"})
      fs::copy_file(package/file,custom/file);
    auto result=mac::detect({mac,custom});
    CHECK(result.plan==mac::Plan::Reuse && result.path==custom);
    std::cout << "Official x64 PE and reuse/partial/absent detection passed\n";
  }
  auto old = Ini::read(main);
  Controller state(argv[1],user);
  state.connect(mac);
  auto &backend=state.backend;
  std::cout << (backend.linked() ? "symlinks" : "direct path") << std::endl;
  CHECK(fs::equivalent(backend.config,main));
  CHECK(fs::equivalent(backend.profiles,mac / L"ini"));
  CHECK(fs::equivalent(state.path(), mac / L"ini/Default.ini"));
  auto linked=backend.linked();
  state.setting(L"Theme",2);
  CHECK(Ini::read(main).lines==old.lines);
  CHECK(!fs::exists(main.wstring()+L".bak"));
  for(auto &name : state.choices) {
    state.select(name);
    CHECK(key(state.profileName())==key(name));
  }
  std::cout << state.choices.size() << " profiles read and selected\n";
  state.select(L"Clean Dark.ini");
  CHECK(Ini::read(main).get(L"General",L"AlternativeFile")==L"ini\\Clean Dark.ini");
  CHECK(Ini::read(main).rows(L"YeyeType").empty());
  state.draft.set(L"General",L"NormalWeight",L"13");
  state.save();
  CHECK(Ini::read(mac / L"ini/Clean Dark.ini").number(L"General",L"NormalWeight",0)==13);
  CHECK(fs::equivalent(state.path(),mac / L"ini/Clean Dark.ini"));
  CHECK(!linked || (fs::is_symlink(backend.config) && fs::is_symlink(backend.profiles)));
  state.connect(mac);
  CHECK(state.global.number(L"YeyeType",L"Theme",0)==2);
  state.rule(L"test-app.exe",false,true);
  CHECK(Ini::read(main).names(L"UnloadDll").contains(L"test-app.exe"));
  auto wizard=Ini::read(main);
  wizard.set(L"General",L"AlternativeFile", (mac/L"ini/Default.ini").wstring());
  wizard.save(main);
  bool blocked=false;
  try {state.select(L"Default.ini");} catch (...) {blocked=true;}
  CHECK(blocked);
  state.connect(mac);
  CHECK(fs::equivalent(state.path(),mac/L"ini/Default.ini"));
  auto other=work/L"other";
  fs::create_directories(other/L"MacType/ini");
  Ini prior;
  prior.set(L"General",L"Name",L"Unrelated");
  prior.save(other/L"MacType/MacType.ini");
  Controller second(argv[1],other);
  second.connect(mac);
  CHECK(!second.backend.linked());
  CHECK(fs::equivalent(second.backend.config,main));
  CHECK(Ini::read(other/L"MacType/MacType.ini").lines==prior.lines);
  auto external=work/L"用户方案"/L"Default.ini";
  fs::create_directories(external.parent_path());
  fs::copy_file(mac/L"ini/Default.ini",external);
  wizard.set(L"General",L"AlternativeFile", external.wstring());
  wizard.save(main);
  state.connect(mac);
  CHECK(state.profileName()==L"@custom\\Default.ini");
  CHECK(fs::equivalent(backend.externalLink,external));
  CHECK(backend.readPath(state.global)==backend.externalLink);
  CHECK(!linked || fs::is_symlink(backend.externalLink));
  CHECK(Ini::read(main).lines==wizard.lines);
  auto standard=Ini::read(mac/L"ini/Default.ini");
  state.draft.set(L"General",L"NormalWeight",L"42");
  state.save();
  CHECK(Ini::read(external).number(L"General",L"NormalWeight",0)==42);
  CHECK(Ini::read(mac/L"ini/Default.ini").lines==standard.lines);
  CHECK(!linked || fs::is_symlink(backend.externalLink));
  state.select(L"Default.ini");
  state.connect(mac);
  state.select(L"@custom\\Default.ini");
  CHECK(fs::equivalent(state.path(),external));
  state.saveAs(L"CustomCopy");
  CHECK(fs::equivalent(state.path(),mac/L"ini/CustomCopy.ini"));
  CHECK(fs::is_regular_file(external));
  std::cout << "External custom configuration, name collision, save and copy passed\n";
  std::cout << "MacType settings, original file updates and conflict handling passed\n";
  return 0;
} catch(const std::exception &e) {std::cerr << e.what() << std::endl;return 1;}
