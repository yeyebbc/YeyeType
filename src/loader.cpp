// SPDX-License-Identifier: GPL-3.0-only
// YeyeLoader.exe: user-session supervisor that attaches YeyeHook.dll to
// third-party processes, following MacType's global load behaviour.
#include "controller.hpp"
#include "inject.hpp"
#include "inject_win.hpp"
#include "service_state.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <iterator>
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
// creation. A birth-time injection would race ahead of those policies and
// break the browser's own hardening and startup; leave them to the full sweep
// (which sees the finished policies and skips them). Only browser UI
// processes need the early path: the tab strip is rasterized before the
// periodic sweep would arrive.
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
      if (!text->buffer ||
          text->length > size - sizeof(UnicodeString))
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

// Browser UI text layouts such as Chrome's tab strip are rasterized almost
// immediately after process creation; a full periodic sweep (hundreds of
// milliseconds) arrives too late and the cached title keeps the native
// fallback font. Poll the much cheaper process id list and inject newly born
// eligible processes before their first frame. The full sweep remains the
// authority for existing processes, rule changes, and retirements.
void watchNew(const fs::path &dir, const fs::path &dll,
              std::atomic<bool> &stop) {
  auto readPids = [](std::vector<DWORD> &out) {
    out.resize(4096);
    DWORD needed = 0;
    if (!EnumProcesses(out.data(), DWORD(out.size() * sizeof(DWORD)),
                       &needed))
      return false;
    out.resize(needed / sizeof(DWORD));
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return true;
  };
  std::vector<DWORD> seen;
  if (!readPids(seen))
    return;
  std::vector<DWORD> now, born;
  while (!stop.load(std::memory_order_relaxed)) {
    if (readPids(now)) {
      born.clear();
      std::set_difference(now.begin(), now.end(), seen.begin(), seen.end(),
                          std::back_inserter(born));
      if (!born.empty()) {
        for (DWORD pid : born) {
          if (stop.load(std::memory_order_relaxed))
            break;
          if (pid == GetCurrentProcessId())
            continue;
          Handle process{OpenProcess(
              PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION |
                  PROCESS_VM_READ,
              FALSE, pid)};
          if (!process.h || limitOf(process.h) != Limit::None)
            continue;
          wchar_t path[32768]{};
          DWORD length = DWORD(std::size(path));
          if (!QueryFullProcessImageNameW(process.h, 0, path, &length))
            continue;
          auto name = key(fs::path(path).filename().wstring());
          if (!chromiumBrowser(name))
            continue;
          if (chromiumHelper(process.h))
            continue;
          Settings settings;
          try {
            settings = Settings::read(dir);
          } catch (const std::exception &) {
            continue;
          }
          if (!settings.on)
            continue;
          std::vector<Host> one;
          one.push_back({pid, std::move(name), true, false, false});
          auto targets =
              plan(one, settings.global, settings.profile, settings.on);
          if (!targets.empty() && targets[0].step == Step::Inject)
            inject::inject(pid, dll);
        }
        seen = now;
      }
    }
    Sleep(5);
  }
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
  std::atomic<bool> watchStop{false};
  struct WatchCtx {
    const fs::path *dir;
    const fs::path *dll;
    std::atomic<bool> *stop;
  } watchCtx{&dir, &dll, &watchStop};
  HANDLE watchThread = nullptr;
  if (!dll.empty() && fs::exists(dll)) {
    auto body = [](LPVOID param) -> DWORD {
      const auto *ctx = static_cast<const WatchCtx *>(param);
      watchNew(*ctx->dir, *ctx->dll, *ctx->stop);
      return 0;
    };
    watchThread = CreateThread(nullptr, 0, body, &watchCtx, 0, nullptr);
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
  watchStop.store(true, std::memory_order_relaxed);
  if (watchThread) {
    WaitForSingleObject(watchThread, 5000);
    CloseHandle(watchThread);
  }
  ResetEvent(events.stop.h);
  ResetEvent(events.ready.h);
  return 0;
}
