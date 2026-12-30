// SPDX-License-Identifier: GPL-3.0-only
// YeyeHook.dll: loaded into third-party ARM64 processes by YeyeLoader.exe.
// DllMain only starts a thread. Everything that touches COM, FreeType or
// another module's code runs after the loader lock has been released.
#include "hook_core.hpp"
#include <cwchar>

namespace yy::hook {
std::atomic<bool> active{false};
std::atomic<unsigned> fontEpoch{0};
inject::HookState *state = nullptr;
SRWLOCK lock = SRWLOCK_INIT;
Client client;
} // namespace yy::hook

namespace {
using namespace yy;
inject::StateView stateView;
bool hooksReady = false;

void publish(bool on) {
  auto *view = yy::hook::state;
  if (!view || view->magic != inject::stateMagic)
    return;
  InterlockedExchange(&view->active, on ? 1 : 0);
  InterlockedExchange(&view->installed, hooksReady ? 1 : 0);
  InterlockedExchange(&view->verdict, LONG(yy::hook::client.decision.action));
  InterlockedExchange(&view->generation, yy::hook::client.generation);
  if (!on)
    return;
  try {
    auto name = selected(yy::hook::client.dir,
                         Ini::read(yy::hook::client.dir / L"MacType.ini"))
                    .filename()
                    .wstring();
    wcsncpy_s(view->profile, name.c_str(), _TRUNCATE);
  } catch (...) {
  }
}

DWORD WINAPI worker(LPVOID) {
  stateView = inject::StateView::create(GetCurrentProcessId());
  if (stateView.data) {
    yy::hook::state = stateView.data;
    stateView.data->magic = inject::stateMagic;
    stateView.data->pid = GetCurrentProcessId();
  }
  hooksReady = yy::hook::installGdi();
  // DirectWrite / Direct2D detours only apply parameters, antialias mode and
  // grid-fit alignment (as MacType does); both no-op when disabled.
  yy::hook::installDWrite();
  yy::hook::installD2D();
  for (;;) {
    bool on = false;
    {
      yy::hook::Guard guard;
      on = hooksReady && yy::hook::client.refresh();
      yy::hook::active.store(on, std::memory_order_release);
    }
    publish(on);
    Sleep(500);
  }
}
} // namespace

// Optional override for an isolated home directory (tests, service hosts).
extern "C" __declspec(dllexport) void YeyeHookHome(const wchar_t *dir) {
  if (!dir || !*dir)
    return;
  yy::hook::Guard guard;
  yy::hook::client.dir = dir;
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(module);
    HANDLE thread = CreateThread(nullptr, 0, worker, nullptr, 0, nullptr);
    if (thread)
      CloseHandle(thread);
  }
  return TRUE;
}
