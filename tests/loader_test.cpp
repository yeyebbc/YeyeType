// SPDX-License-Identifier: GPL-3.0-only
// End-to-end check of the MacType-style loader: an unrelated GDI process is
// started, YeyeLoader.exe attaches YeyeHook.dll from the outside, and only
// the IncludeModule allow-list entry is touched.
#include "controller.hpp"
#include "hook_state.hpp"
#include "inject_win.hpp"
#include <functional>
#include <iostream>
using namespace yy;
#define CHECK(expr)                                                            \
  if (!(expr))                                                                 \
    throw std::runtime_error(#expr)

namespace {
bool wait(const std::function<bool()> &ready, int ms = 10000) {
  for (int i = 0; i < ms / 50; ++i) {
    if (ready())
      return true;
    Sleep(50);
  }
  return false;
}
struct Child {
  PROCESS_INFORMATION info{};
  Child(const fs::path &exe, const S &args = {}) {
    S command = L"\"" + exe.wstring() + L"\"" + (args.empty() ? L"" : L" " + args);
    STARTUPINFOW start{sizeof start};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, nullptr, &start, &info))
      throw std::runtime_error("Cannot start child");
  }
  ~Child() {
    if (info.hProcess) {
      TerminateProcess(info.hProcess, 0);
      CloseHandle(info.hThread);
      CloseHandle(info.hProcess);
    }
  }
  DWORD waitFor(DWORD ms) {
    if (WaitForSingleObject(info.hProcess, ms) != WAIT_OBJECT_0)
      return STILL_ACTIVE;
    DWORD code = 0;
    return GetExitCodeProcess(info.hProcess, &code) ? code : 1;
  }
};
} // namespace

int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 4);
  const fs::path seed = argv[1], loader = argv[2], host = argv[3];
  auto root = fs::current_path() /
              (L"test-loader-" + std::to_wstring(GetCurrentProcessId()));
  auto home = root / L"YeyeType";
  fs::create_directories(home / L"ini");
  fs::copy_file(seed / L"MacType.ini", home / L"MacType.ini");
  fs::copy_file(seed / L"ini" / L"Default.ini", home / L"ini" / L"Default.ini");
  auto config = Ini::read(home / L"MacType.ini");
  config.set(L"YeyeType", L"Enabled", L"1");
  config.set(L"YeyeType", L"AllowOnly", L"1");
  config.add(L"IncludeModule", L"injecthost.exe");
  config.save(home / L"MacType.ini");
  CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()) != 0);

  Child target{host};
  if (WaitForSingleObject(target.info.hProcess, 0) == WAIT_OBJECT_0) {
    DWORD code = 0;
    GetExitCodeProcess(target.info.hProcess, &code);
    std::wcerr << L"host exited early with " << code << L"\n";
    throw std::runtime_error("host exited early");
  }
  std::wcout << L"host pid=" << target.info.dwProcessId << L"\n";
  {
    Child sweep{loader, L"--once --verbose --list"};
    CHECK(sweep.waitFor(20000) == 0);
  }
  if (WaitForSingleObject(target.info.hProcess, 0) == WAIT_OBJECT_0) {
    DWORD code = 0;
    GetExitCodeProcess(target.info.hProcess, &code);
    std::wcerr << L"host exited during sweep with " << code << L"\n";
  }
  inject::StateView view;
  if (!wait([&] {
        view = inject::StateView::open(target.info.dwProcessId);
        return view.valid() && view.data->active == 1 &&
               view.data->glyphs > 0;
      })) {
    std::wcerr << L"state valid=" << (view.valid() ? 1 : 0)
               << (view.data ? std::wstring(L" active=") +
                                   std::to_wstring(view.data->active) +
                                   L" installed=" +
                                   std::to_wstring(view.data->installed) +
                                   L" verdict=" +
                                   std::to_wstring(view.data->verdict) +
                                   L" glyphs=" +
                                   std::to_wstring(view.data->glyphs)
                             : std::wstring(L" (no mapping)"))
               << L"\n";
    throw std::runtime_error("remote hook did not activate");
  }
  std::wcout << L"remote process " << target.info.dwProcessId
             << L" drawing with FreeType: " << view.data->glyphs
             << L" glyphs, profile " << view.data->profile << L"\n";
  CHECK(view.data->installed == 1);
  CHECK(view.data->verdict == int(Action::Eligible));

  config.set(L"YeyeType", L"Enabled", L"0");
  config.save(home / L"MacType.ini");
  CHECK(wait([&] { return view.data->active == 0; }));
  const auto stop = view.data->glyphs;
  Sleep(800);
  CHECK(view.data->glyphs == stop);

  // Immediate sweep request: a tagged supervisor loop is woken by the same
  // signal the manager sends when enabling injection. A fresh host must be
  // attached within one sweep.
  const S tag = L"test-" + std::to_wstring(GetCurrentProcessId());
  Child second{host};
  Child loop{loader, L"--loop --tag " + tag};
  inject::Handle ready;
  CHECK(wait([&] {
    ready = inject::Handle{OpenEventW(
        SYNCHRONIZE, FALSE,
        inject::eventName(inject::readyEvent, tag).c_str())};
    return ready.h && WaitForSingleObject(ready.h, 0) == WAIT_OBJECT_0;
  }, 4000));
  config.set(L"YeyeType", L"Enabled", L"1");
  config.save(home / L"MacType.ini");
  CHECK(inject::requestSweep(tag));
  inject::StateView woken;
  CHECK(wait([&] {
    woken = inject::StateView::open(second.info.dwProcessId);
    return woken.valid() && woken.data->active == 1 &&
           woken.data->glyphs > 0;
  }));
  std::wcout << L"wake-up sweep attached process " << second.info.dwProcessId
             << L": " << woken.data->glyphs << L" glyphs\n";
  CHECK(inject::spawn(L"--stop --tag " + tag, 3000));
  CHECK(loop.waitFor(4000) == 0);

  std::wcout << L"Remote injection, rule filtering, wake-up and fallback tests passed\n";
  if (target.info.hProcess)
    TerminateProcess(target.info.hProcess, 0);
  std::error_code ec;
  fs::remove_all(root, ec);
  return 0;
} catch (const std::exception &e) {
  std::wcerr << L"LoaderTest failed: " << e.what() << L"\n";
  return 1;
}
