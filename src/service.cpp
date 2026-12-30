// SPDX-License-Identifier: GPL-3.0-only
// Optional machine-wide availability switch for cooperating clients.
// The service never reads user files, loads client plugins or opens processes.
#include <mutex>
#include <windows.h>
#include <winsvc.h>
namespace {
std::mutex lock;
SERVICE_STATUS_HANDLE handle;
HANDLE done;
SERVICE_STATUS state{SERVICE_WIN32_OWN_PROCESS, SERVICE_START_PENDING};
void publish(DWORD next) {
  state.dwCurrentState = next;
  state.dwControlsAccepted = next == SERVICE_RUNNING || next == SERVICE_PAUSED
                                 ? SERVICE_ACCEPT_STOP |
                                       SERVICE_ACCEPT_PAUSE_CONTINUE |
                                       SERVICE_ACCEPT_SHUTDOWN
                                 : 0;
  SetServiceStatus(handle, &state);
}
void WINAPI command(DWORD code) {
  std::lock_guard guard(lock);
  if (state.dwCurrentState == SERVICE_STOP_PENDING ||
      state.dwCurrentState == SERVICE_STOPPED)
    return;
  switch (code) {
  case SERVICE_CONTROL_PAUSE:
    publish(SERVICE_PAUSED);
    break;
  case SERVICE_CONTROL_CONTINUE:
    publish(SERVICE_RUNNING);
    break;
  case SERVICE_CONTROL_SHUTDOWN:
  case SERVICE_CONTROL_STOP:
    publish(SERVICE_STOP_PENDING);
    SetEvent(done);
    break;
  default:
    publish(state.dwCurrentState);
  }
}
void WINAPI entry(DWORD, LPWSTR *) {
  {
    std::lock_guard guard(lock);
    handle = RegisterServiceCtrlHandlerW(L"YeyeType", command);
    if (!handle)
      return;
    done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!done) {
      state.dwWin32ExitCode = GetLastError();
      publish(SERVICE_STOPPED);
      return;
    }
    publish(SERVICE_RUNNING);
  }
  WaitForSingleObject(done, INFINITE);
  std::lock_guard guard(lock);
  CloseHandle(done);
  publish(SERVICE_STOPPED);
}
} // namespace
int main() {
  wchar_t name[] = L"YeyeType";
  SERVICE_TABLE_ENTRYW table[] = {{name, entry}, {nullptr, nullptr}};
  return StartServiceCtrlDispatcherW(table) ? 0 : (int)GetLastError();
}
