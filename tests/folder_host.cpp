// SPDX-License-Identifier: GPL-3.0-only
// End-to-end opt-in test, run only after registering the YeyeType namespace.
// IExplorerBrowser hosts the view inside this test application.
#include "file_list.hpp"
#include <iostream>
#include <shlobj.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
using namespace yy::shell;
void expect(HRESULT hr, const char *stage) {
  if (FAILED(hr)) {
    std::cerr << stage << " failed: 0x" << std::hex << hr << std::endl;
    throw std::runtime_error(stage);
  }
}
#define OK(action) expect((action), #action)
#define CHECK(x)                                                               \
  if (!(x))                                                                    \
  throw std::runtime_error(#x)
struct Apartment {
  Apartment() { OK(OleInitialize(nullptr)); }
  ~Apartment() { OleUninitialize(); }
};
struct Window {
  HWND hwnd =
      CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"YeyeType browser test",
                      WS_POPUP | WS_CLIPCHILDREN, 0, 0, 1120, 640, nullptr,
                      nullptr, nullptr, nullptr);
  ~Window() {
    if (hwnd)
      DestroyWindow(hwnd);
  }
};
void messages() {
  MSG msg{};
  for (unsigned i = 0; i < 128 && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE);
       ++i) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}
struct Location {
  PIDLIST_ABSOLUTE pidl{};
  ~Location() { CoTaskMemFree(pidl); }
};
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  Apartment ole;
  Window host;
  CHECK(host.hwnd);
  {
    ComPtr<IPersistFolder2> component;
    OK(CoCreateInstance(classId, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(component.GetAddressOf())));
    std::cout << "Class created\n";
    Location testId;
    OK(SHGetSpecialFolderLocation(nullptr, CSIDL_DESKTOP, &testId.pidl));
    OK(component->Initialize(testId.pidl));
    std::cout << "Folder initialized\n";
    ComPtr<IShellFolder> root;
    OK(component.As(&root));
    ComPtr<IShellView> view;
    OK(root->CreateViewObject(host.hwnd, IID_PPV_ARGS(view.GetAddressOf())));
    std::cout << "IShellView ready\n";
  }
  Location target;
  OK(SHParseDisplayName(argv[1], nullptr, &target.pidl, 0, nullptr));
  {
    ComPtr<IShellFolder> root;
    OK(SHBindToObject(nullptr, target.pidl, nullptr,
                      IID_PPV_ARGS(root.GetAddressOf())));
    ComPtr<IPersistFolder> who;
    OK(root.As(&who));
    CLSID id;
    OK(who->GetClassID(&id));
    CHECK(id == classId);
  }
  std::cout << "Namespace resolved\n";
  for (int pass = 0; pass < 3; pass++) {
    ComPtr<IExplorerBrowser> browser;
    OK(CoCreateInstance(CLSID_ExplorerBrowser, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(browser.GetAddressOf())));
    RECT bounds{0, 0, 1120, 640};
    FOLDERSETTINGS settings{FVM_DETAILS, FWF_SINGLESEL};
    OK(browser->Initialize(host.hwnd, &bounds, &settings));
    OK(browser->SetOptions(EBO_NOTRAVELLOG | EBO_NOBORDER |
                           EBO_NOWRAPPERWINDOW));
    OK(browser->BrowseToIDList(target.pidl, SBSP_ABSOLUTE));
    ComPtr<IShellView> view;
    for (int retry = 0; retry < 120 && !view; retry++) {
      messages();
      browser->GetCurrentView(IID_PPV_ARGS(view.GetAddressOf()));
      if (!view)
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 25, QS_ALLINPUT);
    }
    CHECK(view);
    HWND frame = nullptr;
    OK(view->GetWindow(&frame));
    CHECK(frame);
    auto list = GetDlgItem(frame, listId);
    CHECK(list && ListView_GetItemCount(list) > 0);
    OK(view->Refresh());
    {
      ComPtr<IFolderView> files;
      OK(view.As(&files));
      ComPtr<IExplorerPaneVisibility> panes;
      OK(files->GetFolder(IID_PPV_ARGS(panes.GetAddressOf())));
      EXPLORERPANESTATE bar{};
      OK(panes->GetPaneState(EP_Commands, &bar));
      CHECK((bar & EPS_DEFAULT_OFF) && (bar & EPS_FORCE));
      OK(panes->GetPaneState(EP_NavPane, &bar));
      CHECK(bar == EPS_DONTCARE);
      int count = 0;
      OK(files->ItemCount(SVGIO_ALLVIEW, &count));
      CHECK(count == ListView_GetItemCount(list));
      OK(files->SelectItem(0, SVSI_SELECT | SVSI_FOCUSED));
      OK(files->ItemCount(SVGIO_SELECTION, &count));
      CHECK(count == 1);
      ComPtr<IShellItemArray> chosen;
      OK(view->GetItemObject(SVGIO_SELECTION,
                             IID_PPV_ARGS(chosen.GetAddressOf())));
      DWORD n = 0;
      OK(chosen->GetCount(&n));
      CHECK(n == 1);
      ComPtr<IShellItem> item;
      OK(chosen->GetItemAt(0, item.GetAddressOf()));
      PWSTR path = nullptr;
      OK(item->GetDisplayName(SIGDN_FILESYSPATH, &path));
      yy::fs::path selected(path);
      CoTaskMemFree(path);
      wchar_t row[512]{};
      ListView_GetItemText(list, 0, 0, row, ARRAYSIZE(row));
      CHECK(selected.is_absolute() && selected.filename() == row);
      ComPtr<IDataObject> transfer;
      OK(view->GetItemObject(SVGIO_SELECTION,
                             IID_PPV_ARGS(transfer.GetAddressOf())));
      OK(files->SelectItem(0, SVSI_DESELECT));
      OK(files->ItemCount(SVGIO_SELECTION, &count));
      CHECK(!count);
      CHECK(
          FAILED(files->SelectItem(ListView_GetItemCount(list), SVSI_SELECT)));
      messages();
      std::cout << "Folder selection, filesystem path and pane state passed\n";
    }
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 1120;
    info.bmiHeader.biHeight = -640;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biPlanes = 1;
    void *pixels = nullptr;
    HBITMAP bitmap =
        CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    CHECK(dc && bitmap && SelectObject(dc, bitmap));
    auto snapshot = [&](bool enabled) {
      SendMessageW(list, WM_PRINTCLIENT, (WPARAM)dc,
                   PRF_CLIENT | PRF_ERASEBKGND);
      GdiFlush();
      messages();
      wchar_t value[640]{};
      GetDlgItemTextW(frame, statusId, value, ARRAYSIZE(value));
      yy::S text = value;
      const auto ft = text.find(L"FreeType ");
      CHECK(ft != yy::S::npos);
      auto n = std::stoul(text.substr(ft + 9));
      std::cout << "pass " << pass
                << " visible rows=" << ListView_GetItemCount(list)
                << " FreeType=" << n << std::endl;
      CHECK((n != 0) == enabled);
      return std::vector<unsigned>((unsigned *)pixels,
                                   (unsigned *)pixels + 1120 * 640);
    };
    auto first = snapshot(true);
    SendDlgItemMessageW(frame, comparisonId, BM_CLICK, 0, 0);
    auto native = snapshot(false);
    CHECK(native != first);
    SendDlgItemMessageW(frame, comparisonId, BM_CLICK, 0, 0);
    CHECK(first == snapshot(true));
    DeleteDC(dc);
    DeleteObject(bitmap);
    view.Reset();
    OK(browser->Destroy());
    browser.Reset();
    messages();
    CHECK(!IsWindow(frame));
  }
  std::cout << "Native browser creation and destruction passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
