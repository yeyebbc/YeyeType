// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "hook_state.hpp"
#include "inject.hpp"
#include <psapi.h>
#include <tlhelp32.h>
#include <utility>

namespace yy::inject {
enum class Limit { None, Protected, Machine, Extensions, Unknown };

inline Limit limitOf(HANDLE process) {
  PROCESS_PROTECTION_LEVEL_INFORMATION level{};
  PROCESS_MACHINE_INFORMATION machine{};
  PROCESS_MITIGATION_EXTENSION_POINT_DISABLE_POLICY extension{};
  if (!process || !GetProcessInformation(process, ProcessProtectionLevelInfo,
                                         &level, sizeof level))
    return Limit::Unknown;
  if (level.ProtectionLevel != PROTECTION_LEVEL_NONE)
    return Limit::Protected;
  if (!GetProcessInformation(process, ProcessMachineTypeInfo, &machine,
                             sizeof machine))
    return Limit::Unknown;
  if (machine.ProcessMachine != IMAGE_FILE_MACHINE_ARM64)
    return Limit::Machine;
  if (GetProcessMitigationPolicy(process, ProcessExtensionPointDisablePolicy,
                                 &extension, sizeof extension) &&
      extension.DisableExtensionPoints)
    return Limit::Extensions;
  return Limit::None;
}

struct Handle {
  HANDLE h{};
  Handle() = default;
  explicit Handle(HANDLE value) : h(value) {}
  Handle(const Handle &) = delete;
  Handle &operator=(const Handle &) = delete;
  Handle(Handle &&other) noexcept : h(std::exchange(other.h, nullptr)) {}
  Handle &operator=(Handle &&other) noexcept {
    if (this != &other) {
      if (h && h != INVALID_HANDLE_VALUE)
        CloseHandle(h);
      h = std::exchange(other.h, nullptr);
    }
    return *this;
  }
  ~Handle() {
    if (h && h != INVALID_HANDLE_VALUE)
      CloseHandle(h);
  }
};

inline bool loaded(HANDLE process) {
  HMODULE mods[512];
  DWORD needed = 0;
  if (!process ||
      !EnumProcessModules(process, mods, sizeof mods, &needed))
    return false;
  const size_t count = std::min(size_t(needed / sizeof(HMODULE)),
                                std::size(mods));
  wchar_t name[MAX_PATH];
  for (size_t i = 0; i < count; ++i)
    if (GetModuleBaseNameW(process, mods[i], name, MAX_PATH) &&
        key(name) == L"yeyehook.dll")
      return true;
  return false;
}

inline std::vector<Host> hosts() {
  Handle snap{CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)};
  if (snap.h == INVALID_HANDLE_VALUE)
    return {};
  std::vector<Host> out;
  PROCESSENTRY32W e{sizeof e};
  if (Process32FirstW(snap.h, &e))
    do {
      auto name = key(e.szExeFile);
      if (!name.ends_with(L".exe"))
        continue;
      Handle process{OpenProcess(
          PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, e.th32ProcessID)};
      auto limit = limitOf(process.h);
      Host host{e.th32ProcessID, std::move(name)};
      host.native = limit != Limit::Machine && limit != Limit::Unknown;
      host.restricted = limit != Limit::None && limit != Limit::Machine;
      // Only eligible hosts can carry the hook; skip module enumeration for
      // protected, emulated and unrelated processes.
      host.loaded = process.h && limit == Limit::None && loaded(process.h);
      out.push_back(std::move(host));
    } while (Process32NextW(snap.h, &e));
  return out;
}

// CreateRemoteThread + LoadLibraryW. kernel32 is mapped at the same address
// in every process of the session, so its export works as the thread entry.
// Only ARM64-native, unprotected processes with extension points allowed are
// ever passed here by the loader.
inline bool inject(DWORD pid, const fs::path &dll) {
  const auto image = dll.wstring();
  if (image.size() > 32760)
    return false;
  Handle process{OpenProcess(PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION |
                                 PROCESS_VM_WRITE | PROCESS_VM_READ |
                                 PROCESS_QUERY_INFORMATION,
                             FALSE, pid)};
  if (!process.h || limitOf(process.h) != Limit::None)
    return false;
  const DWORD bytes = DWORD((image.size() + 1) * sizeof(wchar_t));
  void *memory = VirtualAllocEx(process.h, nullptr, bytes,
                                MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!memory)
    return false;
  if (!WriteProcessMemory(process.h, memory, image.c_str(), bytes, nullptr)) {
    VirtualFreeEx(process.h, memory, 0, MEM_RELEASE);
    return false;
  }
  Handle thread{CreateRemoteThread(process.h, nullptr, 0,
                                   reinterpret_cast<LPTHREAD_START_ROUTINE>(
                                       &LoadLibraryW),
                                   memory, 0, nullptr)};
  bool ok = false;
  if (thread.h) {
    WaitForSingleObject(thread.h, 4000);
    DWORD code = 0;
    ok = GetExitCodeThread(thread.h, &code) && code != 0 &&
         code != STILL_ACTIVE;
  }
  VirtualFreeEx(process.h, memory, 0, MEM_RELEASE);
  return ok;
}

inline fs::path hookPath() {
  wchar_t path[32768]{};
  if (!GetModuleFileNameW(nullptr, path, 32768))
    return {};
  return fs::path(path).parent_path() / hookDll;
}

// Wake the supervisor's loop without starting a second scanner or blocking
// the UI. The event is auto-reset and shared by name with YeyeLoader.exe.
inline bool requestSweep(const S &tag = {}) {
  auto name = eventName(sweepEvent, tag);
  Handle wake{CreateEventW(nullptr, FALSE, FALSE, name.c_str())};
  return wake.h && SetEvent(wake.h);
}

// Start (or signal) the supervisor that lives beside the manager executable.
inline bool spawn(const S &args, DWORD waitMs = 0) {
  auto loader = hookPath().parent_path() / loaderExe;
  S command = L"\"" + loader.wstring() + L"\" " + args;
  STARTUPINFOW start{sizeof start};
  PROCESS_INFORMATION info{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &start, &info))
    return false;
  CloseHandle(info.hThread);
  if (waitMs)
    WaitForSingleObject(info.hProcess, waitMs);
  CloseHandle(info.hProcess);
  return true;
}
} // namespace yy::inject
