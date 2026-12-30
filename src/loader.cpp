// SPDX-License-Identifier: GPL-3.0-only
// YeyeLoader.exe: user-session supervisor that attaches YeyeHook.dll to
// third-party processes, following MacType's global load behaviour.
#include "controller.hpp"
#include "inject.hpp"
#include "inject_win.hpp"
#include "service_state.hpp"
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace yy;
using namespace yy::inject;

struct Events {
  Handle stop;
  Handle ready;
  Handle sweep;
  bool owner = false;
  explicit Events(bool create, const S &tag = {}) {
    auto name = [&](const wchar_t *base) { return eventName(base, tag); };
    if (create) {
      stop = Handle{CreateEventW(nullptr, TRUE, FALSE, name(stopEvent).c_str())};
      owner = GetLastError() != ERROR_ALREADY_EXISTS;
      ready =
          Handle{CreateEventW(nullptr, TRUE, FALSE, name(readyEvent).c_str())};
      sweep =
          Handle{CreateEventW(nullptr, FALSE, FALSE, name(sweepEvent).c_str())};
    } else {
      stop = Handle{OpenEventW(EVENT_MODIFY_STATE, FALSE, name(stopEvent).c_str())};
      ready = Handle{OpenEventW(SYNCHRONIZE, FALSE, name(readyEvent).c_str())};
    }
  }
};

struct Settings {
  bool on = false;
  int generation = 0;
  Ini global, profile;
  static Settings read(const fs::path &dir) {
    Settings s;
    s.global = Ini::read(dir / L"MacType.ini");
    s.on = gate(s.global, available());
    s.generation = int(s.global.number(L"YeyeType", L"Generation", 0));
    if (s.on)
      s.profile = Ini::read(selected(dir, s.global));
    return s;
  }
};

// Chromium helper processes (renderer, GPU, utility, crashpad) carry --type=
// and are restricted by their parent's process policies shortly after
// creation. Since the window-create signal may fire for such a process too,
// keep the same command-line guard the retired polling path used. The regular
// sweep remains the authority for every other process.
bool chromiumBrowser(const S &name) {
  return name == L"chrome.exe" || name == L"msedge.exe" ||
         name == L"brave.exe" || name == L"vivaldi.exe" ||
         name == L"opera.exe" || name == L"chromium.exe";
}

bool chromiumHelper(HANDLE process) {
  using QueryFn = LONG(NTAPI *)(HANDLE, ULONG, void *, ULONG, ULONG *);
  static const QueryFn query = []() -> QueryFn {
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll ? reinterpret_cast<QueryFn>(
                       GetProcAddress(ntdll, "NtQueryInformationProcess"))
                 : nullptr;
  }();
  if (!query)
    return false;
  struct UnicodeString {
    unsigned short length;
    unsigned short maximumLength;
    wchar_t *buffer;
  };
  ULONG size = 2048;
  std::vector<unsigned char> buffer;
  for (int attempt = 0; attempt < 3; ++attempt) {
    buffer.resize(size);
    ULONG needed = 0;
    const LONG status = query(process, 60 /* ProcessCommandLineInformation */,
                              buffer.data(), size, &needed);
    if (status == 0) {
      const auto *text = reinterpret_cast<const UnicodeString *>(buffer.data());
      if (!text->buffer || text->length > size - sizeof(UnicodeString))
        return false;
      const std::wstring_view command(text->buffer,
                                      text->length / sizeof(wchar_t));
      return command.find(L"--type=") != std::wstring_view::npos;
    }
    if (needed > size) {
      size = needed + 64;
      continue;
    }
    return false;
  }
  return false;
}

struct EventProbe {
  const fs::path *dir = nullptr;
  const fs::path *dll = nullptr;
};
EventProbe g_probe;

// Injected from the system window-create notification. Chromium browser UI
// layouts (the tab strip first) are rasterized soon after the first window
// appears; this avoids waiting for the periodic sweep without a polling
// thread or PID enumeration.
void inspectWindowProcess(DWORD pid) {
  if (!g_probe.dir || !g_probe.dll || !pid ||
      pid == GetCurrentProcessId())
    return;
  Handle process{OpenProcess(PROCESS_QUERY_INFORMATION |
                                 PROCESS_QUERY_LIMITED_INFORMATION |
                                 PROCESS_VM_READ,
                             FALSE, pid)};
  if (!process.h || limitOf(process.h) != Limit::None)
    return;
  wchar_t path[32768]{};
  DWORD length = DWORD(32768);
  if (!QueryFullProcessImageNameW(process.h, 0, path, &length))
    return;
  auto name = key(fs::path(path).filename().wstring());
  if (!chromiumBrowser(name) || chromiumHelper(process.h) ||
      loaded(process.h))
    return;
  try {
    Settings settings = Settings::read(*g_probe.dir);
    if (!settings.on)
      return;
    std::vector<Host> one;
    one.push_back({pid, std::move(name), true, false, false});
    auto targets = plan(one, settings.global, settings.profile, settings.on);
    if (!targets.empty() && targets[0].step == Step::Inject)
      inject::inject(pid, *g_probe.dll);
  } catch (const std::exception &) {
  }
}

void CALLBACK onWindowCreated(HWINEVENTHOOK, DWORD event, HWND hwnd,
                              LONG idObject, LONG, DWORD, DWORD) {
  if (event != EVENT_OBJECT_CREATE || idObject != OBJID_WINDOW || !hwnd)
    return;
  DWORD pid = 0;
  if (GetWindowThreadProcessId(hwnd, &pid) && pid)
    inspectWindowProcess(pid);
}

struct WatchCtx {
  const fs::path *dir;
  const fs::path *dll;
  HANDLE stop;
  HANDLE ready;
};

// The sweeps can take tens of milliseconds; pumping window events on a
// separate idle thread keeps window-create handling immediate. The thread
// blocks on the stop event otherwise and performs no polling.
DWORD WINAPI watchEvents(LPVOID param) {
  const auto *ctx = static_cast<const WatchCtx *>(param);
  g_probe = {ctx->dir, ctx->dll};
  MSG warm{};
  PeekMessageW(&warm, nullptr, 0, 0, PM_NOREMOVE);
  const HWINEVENTHOOK hook =
      SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_CREATE, nullptr,
                      onWindowCreated, 0, 0,
                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
  if (ctx->ready)
    SetEvent(ctx->ready);
  if (!hook) {
    g_probe = {};
    return 0;
  }
  for (;;) {
    const DWORD r =
        MsgWaitForMultipleObjects(1, &ctx->stop, FALSE, INFINITE, QS_ALLINPUT);
    if (r == WAIT_OBJECT_0 || r == WAIT_FAILED)
      break;
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  UnhookWinEvent(hook);
  g_probe = {};
  return 0;
}

unsigned sweep(const fs::path &dir, bool verbose, bool list = false,
               bool dry = false) {
  Settings settings;
  try {
    settings = Settings::read(dir);
  } catch (const std::exception &) {
    if (verbose)
      std::printf("config unavailable\n");
    return 0;
  }
  const auto dll = hookPath();
  if (dll.empty() || !fs::exists(dll)) {
    if (verbose)
      std::printf("hook dll missing\n");
    return 0;
  }
  unsigned injected = 0;
  auto targets = plan(hosts(), settings.global, settings.profile, settings.on);
  if (verbose) {
    std::printf("hosts=%zu enabled=%d generation=%d dll=%ls\n",
                targets.size(), int(settings.on), settings.generation,
                dll.c_str());
    for (const auto &t : targets)
      if (t.step != Step::None ||
          t.name.find(L"inject") != S::npos)
        std::wprintf(L"  %u %s step=%d action=%d src=%u native=%d "
                     L"restricted=%d loaded=%d\n",
                     t.pid, t.name.c_str(), int(t.step), int(t.action),
                     t.source, int(t.native), int(t.restricted),
                     int(t.loaded));
    if (list)
      for (const auto &t : targets)
        std::wprintf(L"  list %u %s step=%d action=%d native=%d "
                     L"restricted=%d loaded=%d\n",
                     t.pid, t.name.c_str(), int(t.step), int(t.action),
                     int(t.native), int(t.restricted), int(t.loaded));
  }
  for (const auto &target : targets) {
    if (target.step == Step::Inject && dry) {
      if (verbose)
        std::wprintf(L"would inject %u %s\n", target.pid,
                     target.name.c_str());
      continue;
    }
    if (target.step == Step::Inject && target.pid != GetCurrentProcessId() &&
        inject::inject(target.pid, dll)) {
      ++injected;
      if (verbose)
        std::wprintf(L"injected %u %s\n", target.pid, target.name.c_str());
    } else if (target.step == Step::Retire && verbose) {
      std::wprintf(L"retired %u %s\n", target.pid, target.name.c_str());
    }
  }
  if (verbose)
    std::printf("sweep done: %u injected, generation %d\n", injected,
                settings.generation);
  return injected;
}

void report(const fs::path &dir) {
  std::printf("home=%ls\n", dir.c_str());
  for (const auto &h : hosts()) {
    if (!h.loaded)
      continue;
    auto view = StateView::open(h.pid);
    if (!view.valid())
      continue;
    const bool extended = view.extended();
    std::wprintf(L"%u %s active=%ld generation=%ld glyphs=%lld params=%ld "
                 L"dwrite=%ld dwRuns=%ld dwPerturb=%ld "
                 L"d2d=%ld d2dCtx=%ld d2dCalls=%ld d2dPerturb=%ld %s\n",
                 h.pid, h.name.c_str(), (long)view.data->active,
                 (long)view.data->generation, (long long)view.data->glyphs,
                 extended ? (long)view.data->params : 0L,
                 extended ? (long)view.data->dwrite : 0L,
                 extended ? (long)(view.data->dwRuns + view.data->dwRuns2) : 0L,
                 extended ? (long)view.data->dwPerturb : 0L,
                 extended ? (long)view.data->d2d : 0L,
                 extended ? (long)view.data->d2dCtx : 0L,
                 extended ? (long)view.data->d2dCalls : 0L,
                 extended ? (long)view.data->d2dPerturb : 0L,
                 view.data->profile);
  }
}
} // namespace

int wmain(int argc, wchar_t **argv) {
  bool once = false, stop = false, query = false, verbose = false,
       list = false, dry = false;
  S tag;
  for (int i = 1; i < argc; ++i) {
    S arg = argv[i];
    if (arg == L"--tag" && i + 1 < argc) {
      tag = argv[++i];
      continue;
    }
    once |= arg == L"--once";
    stop |= arg == L"--stop";
    query |= arg == L"--status";
    verbose |= arg == L"--verbose";
    list |= arg == L"--list";
    dry |= arg == L"--dry-run";
  }
  const auto dir = folder();
  if (stop) {
    Events events{false, tag};
    if (events.stop.h && SetEvent(events.stop.h)) {
      std::printf("loader stopped\n");
      return 0;
    }
    std::printf("no loader running\n");
    return 0;
  }
  if (query) {
    report(dir);
    return 0;
  }
  if (once) {
    sweep(dir, true, list, dry);
    return 0;
  }
  Events events{true, tag};
  if (!events.stop.h || !events.ready.h || !events.sweep.h)
    return 1;
  if (!events.owner) {
    std::printf("loader already running\n");
    return 0;
  }
  ResetEvent(events.stop.h);
  SetEvent(events.ready.h);
  const auto dll = hookPath();
  HANDLE watcher = nullptr;
  HANDLE ready = nullptr;
  WatchCtx watchCtx{};
  if (!dll.empty() && fs::exists(dll)) {
    ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    watchCtx = {&dir, &dll, events.stop.h, ready};
    watcher = CreateThread(nullptr, 0, watchEvents, &watchCtx, 0, nullptr);
    if (watcher && ready)
      WaitForSingleObject(ready, 500);
  }
  HANDLE waits[2]{events.stop.h, events.sweep.h};
  for (;;) {
    sweep(dir, false);
    auto signalled = WaitForMultipleObjects(2, waits, FALSE, 700);
    if (signalled == WAIT_OBJECT_0)
      break;
    if (signalled == WAIT_FAILED)
      Sleep(700);
  }
  if (watcher) {
    WaitForSingleObject(watcher, 3000);
    CloseHandle(watcher);
  }
  if (ready)
    CloseHandle(ready);
  ResetEvent(events.stop.h);
  ResetEvent(events.ready.h);
  return 0;
}
