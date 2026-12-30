#pragma once
#include <windows.h>
#include <winsvc.h>
namespace yy {
inline bool available() {
  auto manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager)
    return false;
  auto svc = OpenServiceW(manager, L"YeyeType", SERVICE_QUERY_STATUS);
  CloseServiceHandle(manager);
  if (!svc)
    return false;
  SERVICE_STATUS status{};
  bool running = QueryServiceStatus(svc, &status) &&
                 status.dwCurrentState == SERVICE_RUNNING;
  CloseServiceHandle(svc);
  return running;
}
} // namespace yy
