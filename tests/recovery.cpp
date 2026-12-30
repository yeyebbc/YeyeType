// SPDX-License-Identifier: GPL-3.0-only
#include "loader.hpp"
#include <iostream>
#include <thread>
using namespace yy;
#define CHECK(expr)                                                            \
  if (!(expr))                                                                 \
  throw std::runtime_error(#expr)

std::string bytes(const fs::path &file) {
  std::ifstream stream(file, std::ios::binary);
  if (!stream)
    throw std::runtime_error("Could not read test file");
  return std::string(std::istreambuf_iterator<char>(stream), {});
}
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  const fs::path seed = argv[1];
  auto home = fs::current_path() /
              (L"test-recovery-" + std::to_wstring(GetCurrentProcessId()) +
               L"-" + std::to_wstring(GetTickCount64()));
  {
    auto user = home / L"正常启动与意外退出";
    StartupCheck first(user);
    CHECK(!first.interrupted);
    Controller created(seed, user, first.interrupted);
    CHECK(created.recoveryCopy.empty() && Client(user).refresh());
    first.complete();
    CHECK(!fs::exists(first.marker));
    StartupCheck second(user);
    CHECK(!second.interrupted);
    auto original = bytes(created.path());
    auto old = bytes(user / L"MacType.ini");
    // Simulate an interrupted startup by leaving the pending marker.
    StartupCheck retry(user);
    CHECK(retry.interrupted);
    Controller safe(seed, user, retry.interrupted);
    CHECK(!safe.flag(L"Enabled", true) && !Client(user).refresh());
    CHECK(old == bytes(safe.recoveryCopy));
    CHECK(original == bytes(created.path()) && safe.path() != created.path());
    retry.complete();
    safe.select(L"Default.ini");
    safe.setting(L"Enabled", 1);
    CHECK(Client(user).refresh());
    StartupCheck normal(user);
    Controller reopened(seed, user, normal.interrupted);
    CHECK(!normal.interrupted && reopened.recoveryCopy.empty() &&
          reopened.flag(L"Enabled"));
    normal.complete();
  }
  {
    auto user = home / L"配置信息正在读取";
    Controller manager(seed, user);
    auto current = user / L"MacType.ini";
    manager.setting(L"Enabled", 1);
    auto previous = bytes(current);
    auto reader = [&] {
      HANDLE h =
          CreateFileW(current.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      CHECK(h != INVALID_HANDLE_VALUE);
      return h;
    };
    auto file = reader();
    bool rejected = false;
    try {
      manager.setting(L"Enabled", 0);
    } catch (const std::system_error &e) {
      auto code = e.code().value();
      rejected = code == ERROR_ACCESS_DENIED ||
                 code == ERROR_SHARING_VIOLATION ||
                 code == ERROR_LOCK_VIOLATION;
    }
    CloseHandle(file);
    CHECK(rejected && previous == bytes(current) && manager.flag(L"Enabled"));
    for (const auto &entry : fs::directory_iterator(user))
      CHECK(
          !entry.path().filename().wstring().starts_with(L"MacType.ini.new-"));
    std::jthread temporary([h = reader()] {
      Sleep(30);
      CloseHandle(h);
    });
    manager.setting(L"Enabled", 0);
    temporary.join();
    CHECK(previous == bytes(current.wstring() + L".bak"));
    CHECK(!Client(user).refresh());
  }
  {
    auto user = home / L"损坏的配置文件";
    Controller created(seed, user);
    auto name = created.path();
    auto old = created.active;
    old.set(L"General", L"GammaValue", L"1.76");
    old.save(name);
    created.active.save(name);
    auto backup = bytes(name.wstring() + L".bak");
    std::ofstream(name, std::ios::binary) << "broken profile";
    CHECK(!Client(user).refresh());
    Controller safe(seed, user);
    CHECK(!safe.flag(L"Enabled", true) && safe.path() != name);
    CHECK(bytes(name) == "broken profile" &&
          backup == bytes(name.wstring() + L".bak"));
    CHECK(safe.active.lines == old.lines);
    auto restored = Controller(seed, user);
    CHECK(restored.recoveryCopy.empty() && !Client(user).refresh());
    restored.setting(L"Enabled", 1);
    CHECK(Client(user).refresh());
  }
  {
    auto user = home / L"不可读全局配置";
    Controller created(seed, user);
    created.rule(L"blocked.exe", false, true);
    created.setting(L"Enabled", 1);
    const auto config = user / L"MacType.ini";
    auto backup = bytes(config.wstring() + L".bak");
    std::ofstream(config, std::ios::binary) << "invalid global";
    Controller safe(seed, user);
    CHECK(bytes(safe.recoveryCopy) == "invalid global");
    CHECK(bytes(config.wstring() + L".bak") == backup);
    CHECK(safe.policy().check(L"BLOCKED.exe").action == Action::Skip);
    CHECK(!Client(user).refresh());
  }
  {
    auto user = home / L"目录校验";
    Controller created(seed, user);
    auto g = created.global;
    g.set(L"General", L"AlternativeFile", L"ini\\..\\MacType.ini");
    created.write(g);
    CHECK(!Client(user).refresh());
    Controller safe(seed, user);
    CHECK(!safe.recoveryCopy.empty() && !Client(user).refresh());
    CHECK(safe.path().parent_path() == fs::weakly_canonical(user / L"ini"));
    CHECK(safe.active.lines == Ini::read(seed / L"ini/Default.ini").lines);
  }
  {
    auto user = home / L"profile-titles";
    Controller editor(seed, user);
    const auto original = editor.path();
    const auto initial = bytes(original);
    const auto count = editor.choices.size();
    HANDLE lock = CreateFileW((user / L"MacType.ini").c_str(), GENERIC_READ,
                              FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(lock != INVALID_HANDLE_VALUE);
    for (bool copy : {false, true}) {
      bool failed = false;
      try {
        editor.saveNamed(L"Blocked", copy);
      } catch (const std::exception &) {
        failed = true;
      }
      CHECK(failed && editor.path() == original && bytes(original) == initial);
      CHECK(!fs::exists(user / L"ini/Blocked.ini"));
      CHECK(editor.choices.size() == count);
    }
    CloseHandle(lock);
    auto draft = editor.active;
    draft.set(L"General", L"NormalWeight", L"13");
    editor.edit(draft);
    editor.renameProfile(L"新方案");
    auto renamed = editor.path();
    CHECK(renamed.filename() == L"新方案.ini" && !fs::exists(original));
    CHECK(bytes(renamed.wstring() + L".bak") == initial);
    CHECK(editor.choices.size() == count && !editor.dirty());
    Controller restarted(seed, user);
    CHECK(restarted.path() == renamed && !fs::exists(original));
    CHECK(restarted.active.get(L"General", L"Name") == L"新方案");
    CHECK(restarted.active.number(L"General", L"NormalWeight", 0) == 13);
    const auto unchanged = bytes(renamed);
    restarted.saveAs(L"副本.ini");
    CHECK(restarted.path().filename() == L"副本.ini" &&
          bytes(renamed) == unchanged);
    CHECK(restarted.choices.size() == count + 1);
    for (bool copy : {true, false}) {
      bool rejected = false;
      try {
        restarted.saveNamed(L"新方案", copy);
      } catch (const Controller::NameConflict &) {
        rejected = true;
      }
      CHECK(rejected && bytes(renamed) == unchanged);
    }
    for (auto name : {L"", L"..", L"../other", L"bad:name", L"NUL", L".ini"}) {
      bool rejected = false;
      try {
        restarted.renameProfile(name);
      } catch (const std::invalid_argument &) {
        rejected = true;
      }
      CHECK(rejected && restarted.path().filename() == L"副本.ini");
    }
    restarted.renameProfile(L"Default");
    restarted.renameProfile(L"default");
    CHECK(restarted.path().filename() == L"default.ini");
    CHECK(Controller(seed, user).choices.size() == count + 1);
    const auto exclusions = Controller(seed, user).policy().unload;
    CHECK(exclusions.g.size() == 49 && exclusions.p.size() == 24);
    auto merged = exclusions.g;
    merged.insert(exclusions.p.begin(), exclusions.p.end());
    CHECK(merged.size() == 68);
  }
  std::cout
      << "Startup guard, profile rename, save as and recovery tests passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
