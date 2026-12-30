// SPDX-License-Identifier: GPL-3.0-only
// Optional live DWM test, compiled only with /p:AcrylicProbe=true. No user
// windows are manipulated. The matte is a non-activating test-owned window.
#pragma once
#include "renderer.hpp"
#include "../ui/locale.hpp"
#include <chrono>
#include <iomanip>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Provider.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
// Test-only GPU running time, scoped to this process (not system-wide DWM).
#include <pdh.h>
#include <psapi.h>
#include <pdhmsg.h>
#pragma comment(lib, "pdh.lib")
struct EdgeGpuClock {
  PDH_HQUERY query{};
  PDH_HCOUNTER counter{};
  std::wstring prefix = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
  EdgeGpuClock() {
    if (PdhOpenQueryW(nullptr,0,&query) == ERROR_SUCCESS)
      PdhAddEnglishCounterW(query, L"\\GPU Engine(*)\\Running Time",0,&counter);
  }
  ~EdgeGpuClock() { if (query) PdhCloseQuery(query); }
  double milliseconds() {
    if (!counter || PdhCollectQueryData(query) != ERROR_SUCCESS) return -1;
    DWORD size=0,count=0;
    if (PdhGetRawCounterArrayW(counter,&size,&count,nullptr)!=PDH_MORE_DATA) return -1;
    std::vector<BYTE> buffer(size);
    auto values=reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(buffer.data());
    if(PdhGetRawCounterArrayW(counter,&size,&count,values)!=ERROR_SUCCESS) return -1;
    double total=0;
    bool seen=false;
    for(DWORD i=0;i<count;++i) {
      if (!std::wstring_view(values[i].szName).starts_with(prefix)) continue;
      total+=double(values[i].RawValue.FirstValue)/10000;
      seen=true;
    }
    return seen ? total : -1;
  }
};

namespace yy::window_test {
namespace Xaml = winrt::Microsoft::UI::Xaml;
namespace Controls = Xaml::Controls;
struct Matte {
  HWND h{};
  HWND client;
  static LRESULT CALLBACK paint(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg != WM_PAINT)
      return DefWindowProcW(hwnd, msg, w, l);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rect{};
    GetClientRect(hwnd, &rect);
    auto shade = [&](RECT r, COLORREF c) {
      auto brush = CreateSolidBrush(c);
      FillRect(dc, &r, brush);
      DeleteObject(brush);
    };
    // One permanent matte. Moving the actual client changes what DWM
    // samples without repainting an occluded background window.
    shade(rect, RGB(9, 11, 16));
    LONG wpx = rect.right, hpx = rect.bottom;
    shade({wpx * 36 / 100, 0, wpx * 58 / 100, hpx}, RGB(35, 96, 192));
    shade({wpx * 58 / 100, 0, wpx * 78 / 100, hpx}, RGB(232, 155, 94));
    shade({wpx * 78 / 100, 0, wpx, hpx}, RGB(250, 249, 247));
    EndPaint(hwnd, &ps);
    return 0;
  }
  explicit Matte(HWND window) : client(window) {
    WNDCLASSW type{};
    type.lpfnWndProc = paint;
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = L"YeyeType.TestMatte";
    if (!RegisterClassW(&type))
      winrt::throw_last_error();
    h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, type.lpszClassName,
                        L"", WS_POPUP | WS_DISABLED, 0, 0, 1, 1, nullptr,
                        nullptr, type.hInstance, nullptr);
    if (!h)
      winrt::throw_last_error();
  }
  ~Matte() {
    if (h)
      DestroyWindow(h);
  }
  void show(bool right) {
    RECT rect{};
    GetWindowRect(client, &rect);
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromWindow(client, MONITOR_DEFAULTTONEAREST),
                         &monitor))
      winrt::throw_last_error();
    const auto &work = monitor.rcWork;
    int w = rect.right - rect.left, height = rect.bottom - rect.top;
    int dx = std::min<int>(w * 15 / 100, work.right - work.left - w - 12);
    if (dx < 90)
      throw std::runtime_error("Not enough screen width for composition test");
    int x = (work.right + work.left - w - dx) / 2,
        y = (work.bottom + work.top - height) / 2;
    if (!SetWindowPos(client, nullptr, x + (right ? dx : 0), y, 0, 0,
                      SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE))
      winrt::throw_last_error();
    if (!SetWindowPos(h, client, x, y, w + dx, height,
                      SWP_NOACTIVATE | SWP_SHOWWINDOW))
      winrt::throw_last_error();
    InvalidateRect(h, nullptr, FALSE);
    UpdateWindow(h);
  }
};
winrt::Windows::Foundation::IAsyncAction windowPixels(HWND hwnd,
                                                      yy::Image &image);
inline unsigned at(const yy::Image &image, int x, int y) {
  if (x < 0 || y < 0 || x >= image.width || y >= image.height)
    throw std::runtime_error("Outside client");
  return image.pixels[y * image.width + x] & 0xffffff;
}
template <class A>
void checkTrayMenu(A *app, std::ostream &report) {
  const HWND host = app->trayMenu.windowHandle();
  const Controls::MenuFlyout menu = app->trayMenu.flyout();
  if (!host || host == app->hwnd || !IsWindowVisible(host) || !menu ||
      !app->trayMenu.isOpen() || !menu.IsOpen())
    throw std::runtime_error("Tray flyout not open in a second window");
  const auto items = menu.Items();
#ifdef YY_MACTYPE_X64
  constexpr unsigned count = 6;
#else
  constexpr unsigned count = 7;
#endif
  if (items.Size() != count || !items.GetAt(1).try_as<Controls::MenuFlyoutSeparator>() ||
      !items.GetAt(count - 3).try_as<Controls::MenuFlyoutSeparator>())
    throw std::runtime_error("Tray menu grouping");
  auto profiles = items.GetAt(0).as<Controls::MenuFlyoutSubItem>();
  if (profiles.Text() != tr(L"配置文件") ||
      profiles.Items().Size() != app->state.choices.size() ||
      profiles.IsEnabled() != !app->state.choices.empty())
    throw std::runtime_error("Tray profile list");
  for (unsigned i = 0; i < profiles.Items().Size(); ++i) {
    auto radio = profiles.Items().GetAt(i).as<Controls::RadioMenuFlyoutItem>();
    const auto &name = app->state.choices.at(i);
    if (radio.Text() != winrt::hstring(app->profileLabel(name)) ||
        radio.IsChecked() != (key(name) == key(app->state.profileName())))
      throw std::runtime_error("Tray profile label or checkmark");
  }
  auto command = [&](unsigned i) { return items.GetAt(i).as<Controls::MenuFlyoutItem>(); };
#ifdef YY_MACTYPE_X64
  if (command(2).Text() != tr(app->macDir.empty() ? L"下载 MacType" : L"打开向导"))
    throw std::runtime_error("Tray MacType command");
#else
  const bool enabled = app->state.flag(L"Enabled", true);
  auto toggle = items.GetAt(2).as<Controls::ToggleMenuFlyoutItem>();
  if (toggle.Text() != tr(L"启用字体渲染") || toggle.IsChecked() != enabled ||
      command(3).Text() != tr(L"重新启动渲染") || command(3).IsEnabled() != enabled)
    throw std::runtime_error("Tray render state");
#endif
  if (command(count - 2).Text() != tr(L"打开 YeyeType") ||
      command(count - 1).Text() != tr(L"完全退出"))
    throw std::runtime_error("Tray commands");
  report << "profiles=" << profiles.Items().Size();
  for (unsigned i : {0u, count - 1}) {
    auto item = items.GetAt(i);
    if (!item.IsLoaded() || item.ActualWidth() <= 0 || item.ActualHeight() <= 0)
      throw std::runtime_error("Empty tray menu layout");
    auto peer = Xaml::Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(item);
    if (peer) {
      const auto bounds = peer.GetBoundingRectangle();
      report << " item" << i << "=" << bounds.X << "," << bounds.Y
             << " " << bounds.Width << "x" << bounds.Height;
    }
  }
  report << std::endl;
}
template <class A> winrt::Windows::Foundation::IAsyncAction probe(A *app) {
  Matte matte(app->hwnd);
  auto root = app->root;
  auto nav = app->template get<Controls::NavigationView>(L"Nav");
  std::ofstream report(app->home / L"acrylic.txt");
  bool passed = true;
  auto settle = []() -> winrt::Windows::Foundation::IAsyncAction {
    winrt::apartment_context ui;
    co_await winrt::resume_after(std::chrono::milliseconds(900));
    co_await ui;
  };
  co_await settle();
  const auto scale = root.XamlRoot().RasterizationScale();
  report << "Scale " << scale << std::endl;
  auto memory = [&](const char *phase) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m), sizeof(m)))
      throw std::runtime_error("Memory counters unavailable");
    report << phase << " working_KiB=" << m.WorkingSetSize / 1024
           << " private_KiB=" << m.PrivateUsage / 1024 << std::endl;
  };
  const bool idle = std::filesystem::exists(app->home / L"idle.test");
  if (std::filesystem::exists(app->home / L"tray.test")) {
    if (app->trayMenu.windowHandle()) throw std::runtime_error("Eager tray host");
    app->hideToTray();
    const auto start = GetTickCount64();
    auto checkHidden = [&] {
      if (IsWindowVisible(app->hwnd) || !app->inTray || !app->edges.suspended)
        throw std::runtime_error("Tray menu woke the manager");
    };
    co_await settle();
    checkHidden();
    memory("hidden");
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromWindow(app->hwnd, MONITOR_DEFAULTTONEAREST), &info))
      winrt::throw_last_error();
    auto oldTheme = root.RequestedTheme();
    for (int i = 0; i < 2; ++i) {
      root.RequestedTheme(i ? Xaml::ElementTheme::Dark : Xaml::ElementTheme::Light);
      app->menuAt({info.rcWork.right - 42, info.rcWork.bottom + 12});
      co_await settle();
      checkHidden();
      checkTrayMenu(app, report);
      memory("menu");
      HWND popup{};
      EnumWindows([](HWND h, LPARAM context) -> BOOL {
        DWORD pid{};
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(h)) return TRUE;
        wchar_t type[128]{};
        GetClassNameW(h, type, 128);
        if (std::wstring_view(type) != L"Microsoft.UI.Content.PopupWindowSiteBridge") return TRUE;
        *reinterpret_cast<HWND *>(context) = h;
        return FALSE;
      }, reinterpret_cast<LPARAM>(&popup));
      if (popup) {
        RECT rect{};
        GetWindowRect(popup, &rect);
        report << "popup " << rect.left << "," << rect.top << ".." << rect.right
               << "," << rect.bottom << " work " << info.rcWork.right << ","
               << info.rcWork.bottom << std::endl;
        if (std::filesystem::exists(app->home / L"capture.test")) {
          yy::Image image(1,1);
          co_await windowPixels(popup, image);
          image.bmp(app->home / (i ? L"tray-dark.bmp" : L"tray-light.bmp"));
        }
      }
      co_await settle();
      if (!i) {
        namespace Peers = Xaml::Automation::Peers;
        auto profiles = app->trayMenu.flyout().Items().GetAt(0)
                            .template as<Controls::MenuFlyoutSubItem>();
        auto peer = Peers::FrameworkElementAutomationPeer::CreatePeerForElement(profiles);
        auto expand = peer.GetPattern(Peers::PatternInterface::ExpandCollapse)
                          .template as<Xaml::Automation::Provider::IExpandCollapseProvider>();
        expand.Expand();
        co_await settle();
        if (!profiles.Items().GetAt(0).IsLoaded())
          throw std::runtime_error("Tray submenu not visible");
        checkHidden();
        report << "submenu expanded" << std::endl;
        expand.Collapse();
        co_await settle();
      }
      app->trayMenu.dismiss();
      co_await settle();
      checkHidden();
      if (app->trayMenu.isOpen() || IsWindowVisible(app->trayMenu.windowHandle()))
        throw std::runtime_error("Tray menu remained visible");
    }
    root.RequestedTheme(oldTheme);
    memory("dismissed");
    if (idle) {
      while (!app->reclaimed && GetTickCount64() - start < 70000) co_await settle();
    } else {
      app->reclaimView();
    }
    co_await settle();
    checkHidden();
    memory("idle");
    if (!app->reclaimed || app->trayMenu.windowHandle() || app->trayMenu.flyout())
      throw std::runtime_error("Tray host retained after reclaim");
    report << "reclaim=" << (idle ? "timer" : "forced")
           << " elapsed_ms=" << GetTickCount64() - start << std::endl;
    // Recreate after idle and activate the real Open command via UI Automation.
    app->menuAt({info.rcWork.left + 10, info.rcWork.top + 10});
    co_await settle();
    checkHidden();
    checkTrayMenu(app, report);
    {
      namespace Peers = Xaml::Automation::Peers;
      auto items = app->trayMenu.flyout().Items();
      auto open = items.GetAt(items.Size() - 2);
      auto peer = Peers::FrameworkElementAutomationPeer::CreatePeerForElement(open);
      peer.GetPattern(Peers::PatternInterface::Invoke)
          .template as<Xaml::Automation::Provider::IInvokeProvider>().Invoke();
    }
    co_await settle();
    if (!IsWindowVisible(app->hwnd) || app->inTray || app->edges.suspended)
      throw std::runtime_error("Manager did not restore");
    report << "PASS" << std::endl;
    co_return;
  }
  if (idle) {
    nav.SelectedItem(nav.MenuItems().GetAt(2));
    co_await settle();
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    auto field = app->template get<Controls::TextBox>(L"SampleText");
    field.Text(L"Tray test 文字");
    auto draft = app->state.draft;
    draft.set(L"General", L"RenderWeight", L"1.37");
    app->state.edit(draft);
    app->sync();
    co_await settle();
    auto history = app->state.history.size();
    auto image = app->template get<Controls::Image>(L"AfterLatin");
    if (!image.Source() || app->processRows.empty())
      throw std::runtime_error("Idle test setup");
    app->hideToTray();
    co_await settle();
    app->show();
    co_await settle();
    if (!image.Source() || !IsWindowVisible(app->hwnd) || app->reclaimed)
      throw std::runtime_error("Quick reopen");
    memory("visible");
    app->hideToTray();
    auto start = GetTickCount64();
    co_await settle();
    memory("hidden");
    if (IsWindowVisible(app->hwnd) || !image.Source())
      throw std::runtime_error("Early trim");
    while (!app->reclaimed && GetTickCount64() - start < 70000) co_await settle();
    report << "reclaimed_ms=" << GetTickCount64() - start << std::endl;
    co_await settle();
    memory("idle");
    if (!app->reclaimed || image.Source() || !app->processRows.empty() ||
        !app->running.empty() || !app->edges.suspended)
      throw std::runtime_error("View resources retained");
    app->sync();
    if (image.Source()) throw std::runtime_error("Hidden sync recreated preview");
    app->show();
    co_await settle();
    memory("restored");
    if (!IsWindowVisible(app->hwnd) || !image.Source() || app->edges.suspended ||
        field.Text() != L"Tray test 文字" || app->state.history.size() != history ||
        draft.lines != app->state.draft.lines)
      throw std::runtime_error("Lost view or draft");
    nav.SelectedItem(nav.MenuItems().GetAt(2));
    co_await settle();
    if (app->processRows.empty()) throw std::runtime_error("Lost process rows");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"tint.test")) {
    auto window = app->win.AppWindow();
    window.ResizeClient({int(920 * scale), int(570 * scale)});
    auto tint = app->template get<Controls::Border>(L"WindowTint");
    auto paper = app->template get<Controls::Border>(L"WizardPaper");
    nav.SelectedItem(nav.MenuItems().GetAt(0));
    co_await settle();
    matte.show(false);
    co_await settle();
    for (bool dark : {false, true}) {
      root.RequestedTheme(dark ? Xaml::ElementTheme::Dark : Xaml::ElementTheme::Light);
      co_await settle();
      Controls::Border prior;
      prior.IsHitTestVisible(false);
      Controls::Grid::SetRowSpan(prior, 3);
      auto children = root.template as<Controls::Grid>().Children();
      children.InsertAt(0, prior);
      unsigned previous = 0;
      for (bool current : {false, true}) {
        winrt::Windows::UI::Color old = dark ? winrt::Windows::UI::Color{64,0,0,0}
                                      : winrt::Windows::UI::Color{80,255,255,255};
        prior.Background(Xaml::Media::SolidColorBrush(old));
        prior.Visibility(current ? Xaml::Visibility::Collapsed : Xaml::Visibility::Visible);
        tint.Visibility(current ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
        S stem = S(dark ? L"dark" : L"light") + (current ? L"-new" : L"-old");
        yy::Image a(1, 1), b(1, 1);
        matte.show(false);
        co_await settle();
        co_await windowPixels(app->hwnd, a);
        a.bmp(app->home / (stem + L".bmp"));
        matte.show(true);
        co_await settle();
        co_await windowPixels(app->hwnd, b);
        b.bmp(app->home / (stem + L"-shift.bmp"));
        int x = int(a.width * .60), y = int(485 * scale);
        auto blue = at(a, x, y), orange = at(b, x, y);
        unsigned delta = 0;
        for (int bits : {0,8,16})
          delta += std::abs(int((blue >> bits) & 255) - int((orange >> bits) & 255));
        auto pos = paper.TransformToVisual(root).TransformPoint({0,0});
        int changed = 0;
        for (int j = int((pos.Y+12)*scale); j < int((pos.Y+paper.ActualHeight()-12)*scale); ++j)
          for (int k = int((pos.X+12)*scale); k < int((pos.X+paper.ActualWidth()-12)*scale); ++k)
            changed += at(a,k,j) != at(b,k,j);
        report << (dark ? "dark" : "light") << (current ? " new " : " old ")
               << std::hex << blue << " -> " << orange << std::dec
               << " delta " << delta << " proof changes " << changed << std::endl;
        passed &= (blue & 255) > (blue >> 16) && (orange >> 16) > (orange & 255) &&
                  changed == 0 && delta > 0 && (!current || delta < previous);
        previous = delta;
      }
      children.RemoveAt(0);
    }
    if (!passed) throw std::runtime_error("Tint test failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"edges.test")) {
    auto window = app->win.AppWindow();
    window.ResizeClient({int(912 * scale), int(638 * scale)});
    root.RequestedTheme(Xaml::ElementTheme::Light);
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    auto list = app->template get<Controls::ScrollViewer>(L"Parameters");
    auto &edges = app->edges;
    co_await settle();
    auto snap = [&](const wchar_t *name) -> winrt::Windows::Foundation::IAsyncAction {
      co_await settle();
      auto &row = edges.regions.at(1);
      report << winrt::to_string(name) << " offset " << list.VerticalOffset()
             << " range " << list.ScrollableHeight() << " active " << edges.layer.Children().Count()
             << " strength " << row.strips[0].strength << " " << row.strips[1].strength
             << " blur " << row.strips[0].blurred << " " << row.strips[1].blurred
             << " supported " << edges.supported << " fast " << edges.fast
             << " error " << std::hex << unsigned(edges.error.value) << std::dec << std::endl;
      yy::Image shot(1,1);
      for(int attempt=0;;++attempt) {
        bool retry=false;
        try { co_await windowPixels(app->hwnd, shot); }
        catch (std::runtime_error const &) { if(attempt>1) throw; retry=true; }
        if(!retry) break;
        co_await settle();
      }
      shot.bmp(app->home / name);
    };
    auto move = [&](double y) { list.ChangeView(nullptr, y, nullptr, true); };
    SetWindowPos(app->hwnd,HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE);
    SetForegroundWindow(app->hwnd);
    matte.show(false);
    move(0);
    co_await snap(L"top.bmp");
    passed &= edges.regions[1].strips[0].strength == 0;
    move(16);
    co_await snap(L"partial.bmp");
    passed &= std::abs(edges.regions[1].strips[0].strength - .5) < .05;
    move(97);
    co_await snap(L"middle.bmp");
    matte.show(true);
    co_await snap(L"shifted.bmp");
    matte.show(false);
    passed &= edges.regions[1].strips[0].blurred && edges.regions[1].strips[1].blurred;
    const auto range = list.ScrollableHeight();
    const auto activeMargin = list.Margin();
    edges.setEnabled(false);
    co_await snap(L"baseline.bmp");
    report << "transparency-off simulation: layers=" << edges.layer.Children().Count()
           << " restored margin " << list.Margin().Top << " vs immersive " << activeMargin.Top
           << " range difference " << list.ScrollableHeight()-range << std::endl;
    passed &= edges.layer.Children().Count()==0 && list.Margin().Top==0 &&
              list.Margin().Bottom==0 && !edges.regions[1].clip &&
              activeMargin.Top < 0 && std::abs(list.ScrollableHeight()-range)<1;
    edges.setEnabled(true);
    move(list.ScrollableHeight());
    co_await snap(L"bottom.bmp");
    passed &= edges.regions[1].strips[1].strength == 0;
    root.RequestedTheme(Xaml::ElementTheme::Dark);
    move(97);
    co_await snap(L"dark.bmp");
    root.RequestedTheme(Xaml::ElementTheme::Light);
    auto tabStrip = app->template get<Controls::ScrollViewer>(L"TabStrip");
    // Reuse the production effect on a deliberately constrained strip.
    auto previous = tabStrip.MaxWidth();
    tabStrip.MaxWidth(238);
    co_await settle();
    tabStrip.ChangeView(tabStrip.ScrollableWidth()/2,nullptr,nullptr,true);
    co_await snap(L"tabs.bmp");
    auto &tabs = edges.regions.back();
    report << "tab offset " << tabStrip.HorizontalOffset() << "/" << tabStrip.ScrollableWidth()
           << " masks " << tabs.strips[0].blurred << " " << tabs.strips[1].blurred << std::endl;
    passed &= tabs.strips[0].blurred && tabs.strips[1].blurred;
    tabStrip.MaxWidth(previous);
    tabStrip.ChangeView(0.,nullptr,nullptr,true);
    co_await settle();
    nav.SelectedItem(nav.MenuItems().GetAt(2));
    co_await snap(L"processes.bmp");
    passed &= edges.layer.Children().Count() == 0;
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    root.RequestedTheme(Xaml::ElementTheme::Light);
    co_await settle();
    window.ResizeClient({int(700*scale),int(462*scale)});
    co_await settle();
    auto right = app->template get<Controls::ScrollViewer>(L"PreviewScroll");
    right.ChangeView(nullptr,48.,nullptr,true);
    co_await snap(L"preview.bmp");
    passed &= edges.regions[2].strips[0].blurred && !edges.regions[2].strips[1].strength;
    right.ChangeView(nullptr,0.,nullptr,true);
    nav.SelectedItem(nav.MenuItems().GetAt(3));
    co_await settle();
    auto prefs=app->template get<Controls::ScrollViewer>(L"Settings");
    prefs.ChangeView(nullptr,prefs.ScrollableHeight()/2,nullptr,true);
    co_await snap(L"settings.bmp");
    passed &= edges.regions[3].strips[0].blurred;
    nav.SelectedItem(nav.MenuItems().GetAt(0));
    co_await settle();
    auto wizard=app->template get<Controls::ScrollViewer>(L"Wizard");
    wizard.ChangeView(nullptr,wizard.ScrollableHeight(),nullptr,true);
    co_await snap(L"wizard.bmp");
    passed &= wizard.ScrollableHeight()<=0.5 || edges.regions[0].strips[0].blurred;
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    window.ResizeClient({int(912*scale),int(638*scale)});
    co_await settle();
    using Clock = std::chrono::steady_clock;
    auto cpu = [] {
      FILETIME a,b,k,u;
      GetProcessTimes(GetCurrentProcess(), &a,&b,&k,&u);
      auto sec = [](FILETIME f) { return (f.dwHighDateTime*4294967296. + f.dwLowDateTime)*1e-7; };
      return sec(k)+sec(u);
    };
    EdgeGpuClock gpu;
    for (bool on : {false,true,true,false}) {
      edges.setEnabled(on);
      move(48);
      co_await settle();
      std::vector<double> intervals;
      intervals.reserve(180);
      int frame = 0;
      double gpuStart = -1, gpuEnd = -1;
      double cpu0 = 0, seconds = 0, cost = 0;
      Clock::time_point start{}, prev{};
      auto subscription = Xaml::Media::CompositionTarget::Rendering(winrt::auto_revoke,
          [&](auto const &, auto const &) {
        if (frame > 210) return;
        if (frame == 30) gpuStart = gpu.milliseconds();
        auto now = Clock::now();
        if (frame == 30) { start=now; cpu0=cpu(); }
        if (frame > 30) intervals.push_back(std::chrono::duration<double,std::milli>(now-prev).count());
        if (frame == 210) {
          seconds = std::chrono::duration<double>(now-start).count();
          cost = cpu()-cpu0;
          gpuEnd = gpu.milliseconds();
        }
        prev = now;
        move(48 + (list.ScrollableHeight()-96) * (1.-std::abs(60-frame%120)/60.));
        ++frame;
      });
      for (int n=0; n<16 && frame<=210; ++n) co_await settle();
      subscription.revoke();
      if (intervals.size()!=180) throw std::runtime_error("Incomplete frame sample");
      std::sort(intervals.begin(), intervals.end());
      report << "blur=" << on << " n=180 fps=" << 180/seconds << " median_ms=" << intervals[89]
             << " p95_ms=" << intervals[170] << " over25ms="
             << std::count_if(intervals.begin(),intervals.end(),[](double d){return d>25;})
             << " cpu_ms_per_frame=" << cost*1000/180 << " gpu_engine_ms_per_frame=" << (gpuStart>=0 && gpuEnd>=gpuStart ? (gpuEnd-gpuStart)/180 : -1) << std::endl;
    }
    if (!passed) throw std::runtime_error("Edge checks failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"wizard-pan.test")) {
    auto window = app->win.AppWindow();
    auto paper = app->template get<Controls::Border>(L"WizardPaper");
    auto frame = app->template get<Controls::Border>(L"WizardViewport");
    auto view = frame.Child().template as<Controls::ScrollViewer>();
    root.RequestedTheme(Xaml::ElementTheme::Dark);
    // Reproduce elastic overscroll at rest so both boundaries can be sampled.
    Xaml::Media::TranslateTransform shift;
    paper.RenderTransform(shift);
    const auto initial = paper.CornerRadius();
    for (int direction : {1, -1, 0}) {
      window.ResizeClient({int((direction > 0 ? 980 : 660) * scale), int(520 * scale)});
      auto radius = initial;
      if (direction < 0) radius = {initial.TopLeft * 2, initial.TopRight * 2,
                                   initial.BottomRight * 2, initial.BottomLeft * 2};
      paper.CornerRadius(radius);
      co_await settle();
      shift.X(direction * frame.ActualWidth() / 10);
      co_await settle();
      yy::Image bitmap(1, 1);
      co_await windowPixels(app->hwnd, bitmap);
      bitmap.bmp(app->home / (direction > 0 ? L"pan-right.bmp" :
                 direction < 0 ? L"pan-left.bmp" : L"pan-rest.bmp"));
      auto pos = frame.TransformToVisual(root).TransformPoint({0,0});
      int dx = (bitmap.width - int(root.ActualWidth() * scale)) / 2;
      int dy = (bitmap.height - int(root.ActualHeight() * scale)) / 2;
      int x = dx + int((pos.X + (direction > 0 ? frame.ActualWidth() : 0)) * scale);
      int y = dy + int(pos.Y * scale);
      int sign = direction > 0 ? -1 : 1;
      int inset = int(radius.TopLeft * scale);
      report << "shift " << shift.X() << " radius " << frame.CornerRadius().TopLeft
             << " size " << frame.ActualWidth() << " origin " << x << "," << y << std::endl;
      passed &= frame.CornerRadius().TopLeft == radius.TopLeft &&
                view.HorizontalScrollMode() == Controls::ScrollMode::Enabled;
      for (int side : {1, -1}) {
        int edge = y + (side < 0 ? int(frame.ActualHeight() * scale) : 0);
        auto corner = at(bitmap, x + sign * 2, edge + side * 2);
        auto inside = at(bitmap, x + sign * inset, edge + side * 3);
        report << corner << " " << inside << std::endl;
        passed &= corner != 0xffffff && inside == 0xffffff;
      }
    }
    if (!passed) throw std::runtime_error("Wizard preview clipping failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"title.test")) {
    auto window = app->win.AppWindow();
    window.ResizeClient({int(660 * scale), int(520 * scale)});
    app->state.select(L"Clean Dark Greyscale.ini");
    app->sync();
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    root.RequestedTheme(Xaml::ElementTheme::Dark);
    app->template get<Controls::NumberBox>(L"NormalWeight").Value(7);
    auto port = app->template get<Controls::ScrollViewer>(L"TitleScroll");
    auto edit = app->template get<Controls::Button>(L"EditName");
    auto &region = app->edges.regions.back();
    auto shot = [&](const wchar_t *file) -> winrt::Windows::Foundation::IAsyncAction {
      yy::Image bitmap(1, 1);
      co_await windowPixels(app->hwnd, bitmap);
      bitmap.bmp(app->home / file);
    };
    co_await settle();
    auto save = app->template get<Controls::Button>(L"Save");
    auto left = [&](auto const &item) { return item.TransformToVisual(root).TransformPoint({0,0}).X; };
    auto status = app->template get<Controls::TextBlock>(L"DraftStatus");
    auto gap = left(save) - left(status) - status.ActualWidth();
    passed &= left(status) >= left(edit) + edit.ActualWidth();
    report << "inline gap " << gap << " range " << port.ScrollableWidth() << std::endl;
    passed &= save.Visibility() == Xaml::Visibility::Visible && std::abs(gap - 6) <= 1 &&
              port.ScrollableWidth() == 0 && !region.clip;
    co_await shot(L"title-inline.bmp");
    app->template get<Controls::TextBlock>(L"Editing").Text(
        L"Clean Dark Greyscale Extended Typography Profile");
    co_await settle();
    double x = edit.TransformToVisual(root).TransformPoint({0,0}).X;
    auto overlap = port.ActualWidth() - edit.TransformToVisual(port).TransformPoint({0,0}).X;
    auto height = port.ActualHeight();
    report << "height " << height << " range " << port.ScrollableWidth() << " overlap " << overlap
           << " blur " << region.strips[1].blurred << std::endl;
    passed &= port.ScrollableWidth() > 0 && overlap > 0 && region.strips[1].strength > 0;
    co_await shot(L"title.bmp");
    co_await settle();
    co_await settle();
    report << "auto " << port.HorizontalOffset() << std::endl;
    passed &= !app->edges.settings.AnimationsEnabled() || port.HorizontalOffset() > 0;
    passed &= x == edit.TransformToVisual(root).TransformPoint({0,0}).X;
    app->edges.setEnabled(false);
    port.ChangeView(port.ScrollableWidth() / 2, nullptr, nullptr, true);
    app->pauseTitle();
    co_await settle();
    passed &= !region.strips[1].blurred && region.strips[1].strength > 0;
    co_await shot(L"title-fade.bmp");
    app->edges.setEnabled(true);
    window.ResizeClient({int(1200 * scale), int(620 * scale)});
    app->state.select(L"Clean Dark.ini");
    app->sync();
    co_await settle();
    app->template get<Controls::NumberBox>(L"NormalWeight").Value(7);
    co_await settle();
    auto heading = app->template get<Controls::TextBlock>(L"PreviewHeading");
    report << "wide alignment " << left(save) - left(heading) << std::endl;
    passed &= std::abs(left(save) - left(heading)) <= 1;
    co_await shot(L"title-wide.bmp");
    report << "fit " << port.ScrollableWidth() << " height " << port.ActualHeight() << std::endl;
    passed &= port.ScrollableWidth() == 0 && height == port.ActualHeight() && !region.clip;
    if (!passed) throw std::runtime_error("Title check failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"preview-edge.test")) {
    auto window = app->win.AppWindow();
    app->state.select(L"Clean Dark Greyscale.ini");
    app->sync();
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    root.RequestedTheme(Xaml::ElementTheme::Dark);
    auto view = app->template get<Controls::ScrollViewer>(L"PreviewScroll");
    auto reset = app->template get<Controls::Button>(L"Reset");
    auto &region = app->edges.regions.at(2);
    auto y = [&] { return reset.TransformToVisual(view).TransformPoint({0, 0}).Y; };
    bool halfShown = false;
    auto check = [&] {
      double shown = std::clamp(view.ActualHeight() - y(), 0., reset.ActualHeight());
      bool clean = !region.strips[1].visual && !region.end &&
                   (!region.clip || !region.clip.BottomInset());
      report << "height=" << root.ActualHeight() << " offset=" << view.VerticalOffset()
             << "/" << view.ScrollableHeight() << " reset visible DIP=" << shown
             << " top=" << region.strips[0].strength << " bottom clear=" << clean << std::endl;
      passed &= clean;
      halfShown |= shown > 0 && shown < reset.ActualHeight();
    };
    auto capture = [&](const wchar_t *file) -> winrt::Windows::Foundation::IAsyncAction {
      yy::Image shot(1,1);
      co_await windowPixels(app->hwnd, shot);
      shot.bmp(app->home / file);
    };
    for (int h : {480, 575, 610, 620, 625, 640, 700, 620}) {
      window.ResizeClient({int(960*scale), int(h*scale)});
      co_await settle();
      const double mid = view.VerticalOffset() + y() + reset.ActualHeight()/2 - view.ActualHeight();
      view.ChangeView(nullptr, std::clamp(mid, 0., view.ScrollableHeight()), nullptr, true);
      co_await settle();
      check();
    }
    co_await capture(L"preview-partial.bmp");
    view.ChangeView(nullptr, view.ScrollableHeight(), nullptr, true);
    co_await settle();
    check();
    passed &= y()+reset.ActualHeight() <= view.ActualHeight()+.5;
    co_await capture(L"preview-bottom.bmp");
    view.ChangeView(nullptr, 0., nullptr, true);
    co_await settle();
    check();
    passed &= region.strips[0].strength == 0;
    if (!halfShown || !passed) throw std::runtime_error("Preview edge check failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"proof.test")) {
    auto window = app->win.AppWindow();
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    auto view = app->template get<Controls::ScrollViewer>(L"PreviewScroll");
    auto before = app->template get<Controls::ScrollViewer>(L"BeforeScroll");
    auto after = app->template get<Controls::ScrollViewer>(L"AfterScroll");
    auto shown = [&](const wchar_t *name) {
      return app->template get<Controls::Button>(name).Visibility() == Xaml::Visibility::Visible;
    };
    app->state.select(L"Clean Dark.ini");
    app->sync();
    co_await settle();
    auto weight = app->template get<Controls::NumberBox>(L"NormalWeight");
    passed &= !shown(L"RestoreNormalWeight") && !shown(L"RestoreSampleSize");
    weight.Value(8);
    co_await settle();
    passed &= shown(L"RestoreNormalWeight") && !shown(L"RestoreBoldWeight");
    weight.Value(0);
    co_await settle();
    passed &= !shown(L"RestoreNormalWeight");
    report << "Restore visibility " << passed << std::endl;
    for (int width : {660, 800, 1000}) {
      root.RequestedTheme(width == 800 ? Xaml::ElementTheme::Dark : Xaml::ElementTheme::Light);
      window.ResizeClient({int(width * scale), int((width == 660 ? 500 : 640) * scale)});
      app->template get<Controls::ComboBox>(L"SampleSize").SelectedIndex(width == 800 ? 9 : 4);
      co_await settle();
      view.ChangeView(nullptr, view.ScrollableHeight(), nullptr, true);
      co_await settle();
      double gap = root.ActualHeight() - view.ActualHeight() -
                   view.TransformToVisual(root).TransformPoint({0, 0}).Y;
      report << width << " bottom gap " << gap << " overflow " << before.ScrollableWidth();
      passed &= std::abs(gap) < 1;
      for (auto id : {L"BeforePaper", L"AfterPaper"}) {
        auto paper = app->template get<Controls::Border>(id);
        auto right = paper.TransformToVisual(view).TransformPoint({0, 0}).X + paper.ActualWidth();
        report << " inset " << view.ActualWidth() - right;
        passed &= right <= view.ActualWidth() && paper.ActualWidth() > 0;
      }
      report << std::endl;
      yy::Image bitmap(1, 1);
      co_await windowPixels(app->hwnd, bitmap);
      bitmap.bmp(app->home / (L"proof-" + std::to_wstring(width) + L".bmp"));
      passed &= shown(L"RestoreSampleSize") == (width == 800);
      if (width == 660) passed &= before.ScrollableWidth() == 0;
      if (width == 800) {
        before.ChangeView(40., nullptr, nullptr, true);
        co_await settle();
        report << "pan " << before.HorizontalOffset() << " " << after.HorizontalOffset() << std::endl;
        passed &= before.HorizontalOffset() > 0 && before.HorizontalOffset() == after.HorizontalOffset();
        after.ChangeView(0., nullptr, nullptr, true);
        co_await settle();
        passed &= before.HorizontalOffset() == 0;
      }
    }
    if (!passed) throw std::runtime_error("Preview boundary check failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"restore.test")) {
    auto window = app->win.AppWindow();
    auto press = [&](const wchar_t *name) {
      namespace Peers = Xaml::Automation::Peers;
      auto button = app->template get<Controls::Button>(name);
      auto peer = Peers::FrameworkElementAutomationPeer::CreatePeerForElement(button);
      peer.GetPattern(Peers::PatternInterface::Invoke)
          .template as<Xaml::Automation::Provider::IInvokeProvider>().Invoke();
    };
    auto shot = [&](const wchar_t *file) -> winrt::Windows::Foundation::IAsyncAction {
      co_await settle();
      yy::Image bitmap(1, 1);
      co_await windowPixels(app->hwnd, bitmap);
      bitmap.bmp(app->home / file);
    };
    window.ResizeClient({int(1000 * scale), int(700 * scale)});
    app->state.select(L"Clean Dark.ini");
    app->sync();
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    root.RequestedTheme(Xaml::ElementTheme::Light);
    co_await settle();
    auto regular = app->template get<Controls::NumberBox>(L"NormalWeight");
    auto bold = app->template get<Controls::NumberBox>(L"BoldWeight");
    regular.Value(8);
    bold.Value(4);
    co_await shot(L"tuner.bmp");
    press(L"RestoreNormalWeight");
    co_await settle();
    report << "Individual " << regular.Value() << " bold " << bold.Value() << std::endl;
    passed &= regular.Value() == 0 && bold.Value() == 4;
    auto draft = app->state.draft.lines;
    auto tip = app->template get<Controls::TeachingTip>(L"ResetTip");
    auto scroll = app->template get<Controls::ScrollViewer>(L"PreviewScroll");
    scroll.ChangeView(nullptr, scroll.ScrollableHeight(), nullptr, true);
    co_await settle();
    press(L"Reset");
    co_await shot(L"confirm.bmp");
    passed &= tip.IsOpen() && draft == app->state.draft.lines;
    press(L"CancelReset");
    co_await settle();
    passed &= !tip.IsOpen() && draft == app->state.draft.lines;
    press(L"Reset");
    co_await settle();
    press(L"ConfirmReset");
    co_await settle();
    report << "Confirmed " << regular.Value() << " bold " << bold.Value() << std::endl;
    passed &= !tip.IsOpen() && regular.Value() == 0 && bold.Value() == 0;
    window.ResizeClient({int(660 * scale), int(500 * scale)});
    root.RequestedTheme(Xaml::ElementTheme::Dark);
    app->template get<Controls::SelectorBar>(L"Engine").SelectedItem(
        app->template get<Controls::SelectorBar>(L"Engine").Items().GetAt(1));
    co_await shot(L"narrow.bmp");
    if (!passed) throw std::runtime_error("Restore UI check failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"mapping.test")) {
    app->win.AppWindow().ResizeClient({int(940 * scale), int(682 * scale)});
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    app->template get<Controls::CheckBox>(L"Sub").IsChecked(true);
    root.RequestedTheme(Xaml::ElementTheme::Dark);
    auto list = app->template get<Controls::StackPanel>(L"MappingRows");
    auto scroll = app->template get<Controls::ScrollViewer>(L"Parameters");
    auto press = [](Controls::Button button) {
      namespace Peers = Xaml::Automation::Peers;
      auto peer = Peers::FrameworkElementAutomationPeer::CreatePeerForElement(button);
      peer.GetPattern(Peers::PatternInterface::Invoke)
          .as<Xaml::Automation::Provider::IInvokeProvider>().Invoke();
    };
    auto from = app->template get<Controls::TextBox>(L"From");
    auto to = app->template get<Controls::TextBox>(L"To");
    auto apply = app->template get<Controls::Button>(L"ApplyMapping");
    co_await settle();
    auto count = list.Children().Size();
    scroll.ChangeView(nullptr, scroll.ScrollableHeight(), nullptr, true);
    co_await settle();
    for (auto name : {L"Segoe UI Variable", L"Microsoft YaHei UI"}) {
      press(app->template get<Controls::Button>(L"AddMapping"));
      co_await settle();
      from.Text(name);
      to.Text(name[0] == L'S' ? L"Arial" : L"SimSun");
      co_await settle();
      if (!apply.IsEnabled()) throw std::runtime_error("Cannot add rule");
      press(apply);
      co_await settle();
    }
    report << count << " -> " << list.Children().Size() << std::endl;
    if (list.Children().Size() != count + 2) throw std::runtime_error("Missing rules");
    for (auto item : list.Children()) {
      auto row = item.template as<Controls::Grid>();
      unsigned actions = 0;
      for (auto child : row.Children())
        if (child.template try_as<Controls::Button>()) ++actions;
      if (actions != 2 || !row.FindName(L"EditMapping") || !row.FindName(L"DeleteMapping"))
        throw std::runtime_error("Unexpected font rule actions");
    }
    auto add = app->template get<Controls::Button>(L"AddMapping");
    auto y = add.TransformToVisual(scroll).TransformPoint({0, 0}).Y;
    scroll.ChangeView(nullptr, std::clamp(scroll.VerticalOffset() + y - 68.,
                                         0., scroll.ScrollableHeight()), nullptr, true);
    co_await settle();
    yy::Image shot(1, 1);
    co_await windowPixels(app->hwnd, shot);
    shot.bmp(app->home / L"mappings.bmp");
    auto first = [&] { return list.Children().GetAt(0).template as<Controls::Grid>(); };
    press(first().FindName(L"EditMapping").template as<Controls::Button>());
    co_await settle();
    from.Text(L"segoe ui variable");
    co_await settle();
    if (apply.IsEnabled()) throw std::runtime_error("Duplicate not blocked");
    from.Text(L"Microsoft YaHei UI");
    to.Text(L"Microsoft YaHei");
    co_await settle();
    press(apply);
    co_await settle();
    if (app->state.draft.get(L"FontSubstitutes", L"Microsoft YaHei UI") != L"Microsoft YaHei")
      throw std::runtime_error("Edit failed");
    press(first().FindName(L"DeleteMapping").template as<Controls::Button>());
    co_await settle();
    if (list.Children().Size() != count + 1) throw std::runtime_error("Remove failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"accent.test")) {
    auto window = app->win.AppWindow();
    window.ResizeClient({int(940 * scale), int(682 * scale)});
    auto shot = [&](const wchar_t *file) -> winrt::Windows::Foundation::IAsyncAction {
      co_await settle();
      yy::Image bitmap(1, 1);
      co_await windowPixels(app->hwnd, bitmap);
      bitmap.bmp(app->home / file);
    };
    auto press = [&](const wchar_t *name) {
      namespace Peers = Xaml::Automation::Peers;
      auto button = app->template get<Controls::Button>(name);
      auto peer = Peers::FrameworkElementAutomationPeer::CreatePeerForElement(button);
      peer.GetPattern(Peers::PatternInterface::Invoke)
          .template as<Xaml::Automation::Provider::IInvokeProvider>().Invoke();
    };
    root.RequestedTheme(Xaml::ElementTheme::Light);
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    co_await shot(L"tuner.bmp");
    nav.SelectedItem(nav.MenuItems().GetAt(3));
    co_await shot(L"settings.bmp");
    auto menuShot = [&](const wchar_t *file) -> winrt::Windows::Foundation::IAsyncAction {
      auto combo = app->template get<Controls::ComboBox>(L"AccentMode");
      combo.IsDropDownOpen(true);
      co_await shot(file);
      passed &= combo.IsDropDownOpen();
      combo.IsDropDownOpen(false);
      co_await settle();
    };
    co_await menuShot(L"default-menu.bmp");
    auto mode = app->template get<Controls::ComboBox>(L"AccentMode");
    mode.SelectedIndex(1);
    co_await shot(L"palette.bmp");
    auto tip = app->template get<Controls::TeachingTip>(L"AccentTip");
    auto tiles = app->template get<Controls::GridView>(L"Palette");
    auto hex = app->template get<Controls::TextBox>(L"AccentHex");
    report << "Open " << tip.IsOpen() << " tiles " << tiles.Items().Size() << std::endl;
    if (!tip.IsOpen() || tiles.Items().Size() != 48)
      throw std::runtime_error("Palette failed to open");
    tiles.SelectedIndex(28);
    co_await shot(L"picked.bmp");
    report << "Choice " << winrt::to_string(hex.Text()) << std::endl;
    passed &= hex.Text() == yy::accent::hex(yy::accent::fluentPalette[28]);
    hex.Text(L"#FF");
    co_await settle();
    report << "Invalid value disabled " << !app->template get<Controls::Button>(L"AccentSave").IsEnabled() << std::endl;
    passed &= !app->template get<Controls::Button>(L"AccentSave").IsEnabled();
    hex.Text(L"#CF3476");
    co_await settle();
    press(L"AccentSave");
    co_await shot(L"custom.bmp");
    co_await menuShot(L"custom-menu.bmp");
    auto active = yy::accent::Choice::read(app->state.global);
    report << "Mode " << active.mode << " color " << active.custom << std::endl;
    passed &= active.mode == 1 && active.custom == 0xCF3476;
    app->template get<Controls::ComboBox>(L"AccentMode").SelectedIndex(2);
    co_await shot(L"windows.bmp");
    co_await menuShot(L"windows-menu.bmp");
    report << "Windows mode " << yy::accent::Choice::read(app->state.global).mode << std::endl;
    passed &= yy::accent::Choice::read(app->state.global).mode == 2;
    app->template get<Controls::ComboBox>(L"AccentMode").SelectedIndex(0);
    co_await settle();
    window.ResizeClient({int(660 * scale), int(480 * scale)});
    app->root.RequestedTheme(Xaml::ElementTheme::Dark);
    co_await settle();
    co_await menuShot(L"dark-menu.bmp");
    app->template get<Controls::ComboBox>(L"AccentMode").SelectedIndex(1);
    co_await shot(L"compact.bmp");
    passed &= app->template get<Controls::TeachingTip>(L"AccentTip").IsOpen();
    app->template get<Controls::TeachingTip>(L"AccentTip").IsOpen(false);
    co_await settle();
    report << "After cancel " << app->template get<Controls::ComboBox>(L"AccentMode").SelectedIndex() << std::endl;
    passed &= app->template get<Controls::ComboBox>(L"AccentMode").SelectedIndex() == 0;
    if (!passed) throw std::runtime_error("Accent UI check failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"process.test")) {
    auto window = app->win.AppWindow();
    window.ResizeClient({int(840 * scale), int(610 * scale)});
    root.RequestedTheme(Xaml::ElementTheme::Light);
    const bool interactive = std::filesystem::exists(app->home / L"click.test");
    auto snapshot = [&](const wchar_t *file) -> winrt::Windows::Foundation::IAsyncAction {
      yy::Image shot(1, 1);
      co_await windowPixels(app->hwnd, shot);
      shot.bmp(app->home / file);
    };
    nav.SelectedItem(nav.MenuItems().GetAt(3));
    co_await settle();
    auto hide = app->template get<Controls::CheckBox>(L"Hide");
    if (interactive) {
      bool before = hide.IsChecked().Value();
      auto pos = hide.TransformToVisual(root).TransformPoint({0,0});
      for (int i : {0,1}) {
        report << "Tap " << i << " " << (i ? pos.X + 10 : root.ActualWidth()/2)
               << " " << pos.Y + hide.ActualHeight()/2 << std::endl;
        co_await settle();
        bool value = hide.IsChecked().Value();
        report << "Checked " << value << std::endl;
        passed &= value == (i ? before : !before);
      }
    }
    nav.SelectedItem(nav.MenuItems().GetAt(2));
    app->running[L"aaa-example.exe"] = L"";
    app->processes(false);
    auto list = app->template get<Controls::ListView>(L"List");
    list.SelectedIndex(2);
    co_await settle();
    co_await snapshot(L"processes.bmp");
    auto exe = app->template get<Controls::TextBox>(L"Exe");
    auto scope = app->template get<Controls::ComboBox>(L"Scope");
    auto rule = app->template get<Controls::ComboBox>(L"RuleKind");
    const auto w = exe.ActualWidth(), s = scope.ActualWidth();
    rule.IsDropDownOpen(true);
    co_await settle();
    co_await snapshot(L"rules.bmp");
    report << "Editor widths " << w << " " << s << " open " << exe.ActualWidth()
           << " " << scope.ActualWidth() << std::endl;
    passed &= exe.ActualWidth() == w && scope.ActualWidth() == s;
    rule.IsDropDownOpen(false);
    for (int i : {1,2,3,0}) {
      rule.SelectedIndex(i);
      root.UpdateLayout();
      passed &= exe.ActualWidth() == w && scope.ActualWidth() == s;
    }
    co_await settle();
    auto row = list.Items().GetAt(0).template as<Controls::ListViewItem>();
    auto point = row.TransformToVisual(root).TransformPoint({0,0});
    if (interactive) {
      report << "Menu " << point.X+100 << " " << point.Y + row.ActualHeight()/2 << std::endl;
      co_await settle();
      co_await settle();
    } else {
      row.ContextFlyout().ShowAt(row);
      co_await settle();
    }
    report << "Row height " << row.ActualHeight() << " menu " << row.ContextFlyout().IsOpen() << std::endl;
    passed &= row.ContextFlyout().IsOpen() && row.ActualHeight() < 40;
    co_await snapshot(L"context.bmp");
    passed &= list.SelectedIndex() == 0 && exe.Text() == L"aaa-example.exe";
    auto menu = row.ContextFlyout().template as<Controls::MenuFlyout>();
    auto action = menu.Items().GetAt(0).template as<Controls::MenuFlyoutItem>();
    if (menu.IsOpen() && passed && action.IsEnabled()) {
      namespace Peers = Xaml::Automation::Peers;
      auto peer = Peers::FrameworkElementAutomationPeer::CreatePeerForElement(action);
      peer.GetPattern(Peers::PatternInterface::Invoke)
          .template as<Xaml::Automation::Provider::IInvokeProvider>().Invoke();
      co_await settle();
      auto hit = app->state.policy().entries(yy::Rule::Unload).hit(L"aaa-example.exe");
      report << "Global exclusion: " << hit << std::endl;
      passed &= hit == 1;
      if (hit == 1)
        app->state.rule(L"aaa-example.exe", false, false, yy::Rule::Unload);
    } else {
      passed = false;
    }
    menu.Hide();
    co_await settle();
    if (!passed)
      throw std::runtime_error("Process page or checkbox test failed");
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"profile.test")) {
    auto window = app->win.AppWindow();
    window.ResizeClient({int(920 * scale), int(580 * scale)});
    root.RequestedTheme(Xaml::ElementTheme::Light);
    co_await settle();
    yy::Image shot(1, 1);
    co_await windowPixels(app->hwnd, shot);
    shot.bmp(app->home / L"wizard.bmp");
    nav.SelectedItem(nav.MenuItems().GetAt(1));
    co_await settle();
    const auto path = app->state.path();
    const auto draft = app->state.draft.lines;
    auto field = app->template get<Controls::TextBox>(L"SaveName");
    auto tip = app->template get<Controls::TeachingTip>(L"NameTip");
    for (int i : {0, 1}) {
      app->editName(true);
      co_await settle();
      if (!tip.IsOpen() || !field.IsLoaded() || field.Text() != path.stem().wstring())
        throw std::runtime_error("Name editor failed to open");
      co_await windowPixels(app->hwnd, shot);
      shot.bmp(app->home / (i ? L"editor-dark.bmp" : L"editor.bmp"));
      field.Text(L"Unsaved test name");
      auto cancel = app->template get<Controls::Button>(L"CancelName");
      auto pt = cancel.TransformToVisual(root).TransformPoint({0,0});
      report << "Editor " << i << " cancel at " << pt.X + cancel.ActualWidth()/2
             << " " << pt.Y + cancel.ActualHeight()/2 << std::endl;
      if (std::filesystem::exists(app->home / L"click.test")) {
        for (int n=0; n<6 && tip.IsOpen(); ++n)
          co_await settle();
      } else {
        app->editName(false);
      }
      co_await settle();
      if (tip.IsOpen() || app->editingName || !field.Text().empty() ||
          app->state.path() != path || app->state.draft.lines != draft)
        throw std::runtime_error("Profile cancellation failed");
      report << "Canceled " << i << std::endl;
      if (!i) {
        window.ResizeClient({int(660 * scale), int(480 * scale)});
        root.RequestedTheme(Xaml::ElementTheme::Dark);
        co_await settle();
      }
    }
    report << "PASS" << std::endl;
    co_return;
  }
  if (std::filesystem::exists(app->home / L"navigation.test")) {
    auto window = app->win.AppWindow();
    auto strip = app->template get<Controls::ScrollViewer>(L"TabStrip");
    root.RequestedTheme(Xaml::ElementTheme::Light);
    for (int width : {988, 686, 660, 900, 988}) {
      int height = width == 660 ? 730 : 612;
      window.ResizeClient({int(width * scale), int(height * scale)});
      co_await settle();
      auto first = nav.MenuItems().GetAt(0).template as<Controls::NavigationViewItem>();
      auto last = nav.MenuItems().GetAt(3).template as<Controls::NavigationViewItem>();
      auto logo = app->template get<Controls::Image>(L"HeaderIcon");
      double start = logo.TransformToVisual(root).TransformPoint({0, 0}).X + logo.ActualWidth();
      double end = root.ActualWidth() - window.TitleBar().RightInset() / scale;
      double left = first.TransformToVisual(root).TransformPoint({0, 0}).X;
      double right = last.TransformToVisual(root).TransformPoint({0, 0}).X + last.ActualWidth();
      double x = strip.TransformToVisual(root).TransformPoint({0, 0}).X;
      double edge = x + strip.ActualWidth();
      report << "width " << root.ActualWidth() << " safe " << start << " ... " << end
             << " viewport " << x << " ... " << edge << " tabs " << left << " ... " << right
             << " side gaps " << left - start << " / " << end - right << std::endl;
      passed &= left >= x - 1 && right <= edge + 1 && edge <= end - 44 &&
                (width < 768 ? std::abs(x - start - 10) < 3 :
                 x > start);
      yy::Image capture(1, 1);
      co_await windowPixels(app->hwnd, capture);
      if (width >= 768) {
        // Independent DWM check: find the four visible edges, including the
        // native minimize stroke which is not present in a XAML bitmap.
        const int frame = (capture.width - window.ClientSize().Width) / 2;
        auto px = [&](double dip) { return frame + int(std::lround(dip * scale)); };
        auto edges = [&](int from, int to) {
          std::pair<int,int> span{to, from};
          for (int y = int(14 * scale); y < int(36 * scale); ++y)
            for (int col = from; col < to; ++col) {
              auto color = at(capture, col, y);
              int sum = (color & 255) + ((color >> 8) & 255) + (color >> 16);
              if (sum < 3 * 135) {
                span.first = std::min(span.first, col);
                span.second = std::max(span.second, col + 1);
              }
            }
          return span;
        };
        auto iconEnd = edges(px(8), px(start + 4)).second;
        auto [lo, hi] = edges(px(x), px(edge));
        auto dash = edges(px(end), px(end + (root.ActualWidth() - end) / 3));
        report << "Ink px iconEnd=" << iconEnd << " tabs=[" << lo << "," << hi
               << ") minimize=[" << dash.first << "," << dash.second << ") gaps="
               << lo - iconEnd << "/" << dash.first - hi << std::endl;
        passed &= iconEnd > px(8) && hi > lo && dash.second > dash.first &&
                  std::abs((lo - iconEnd) - (dash.first - hi)) <= 2;
      }
      capture.bmp(app->home / (L"nav-" + std::to_wstring(width) + L".bmp"));
    }
    if (!passed)
      throw std::runtime_error("Live title bar layout failed");
    report << "PASS" << std::endl;
    co_return;
  }
  matte.show(false);
  // A process started by a headless build can have a visible but inactive
  // window. Acrylic needs a foreground, composed surface before sampling.
  for (int i = 0; i < 14 && GetForegroundWindow() != app->hwnd; ++i)
    co_await settle();
  if (GetForegroundWindow() != app->hwnd)
    throw std::runtime_error(
        "Activate the test window for the desktop Acrylic test");
  // Warm the composition pipeline on this specific HWND before creating
  // the first pair. The initial redirection surface can still be empty.
  yy::Image warmup(1, 1);
  co_await windowPixels(app->hwnd, warmup);
  co_await settle();
  co_await settle();
  for (int i = 0; i < 4; ++i) {
    bool tuner = i >= 2, dark = i % 2 != 0;
    root.RequestedTheme(dark ? Xaml::ElementTheme::Dark
                             : Xaml::ElementTheme::Light);
    nav.SelectedItem(nav.MenuItems().GetAt(tuner ? 1 : 0));
    app->template get<Controls::CheckBox>(L"DarkPaper").IsChecked(dark);
    app->preview();
    root.UpdateLayout();
    const S stem =
        S(tuner ? L"tuner" : L"wizard") + (dark ? L"-dark" : L"-light");
    matte.show(false);
    co_await settle();
    yy::Image first(1, 1), second(1, 1);
    co_await windowPixels(app->hwnd, first);
    first.bmp(app->home / (stem + L"-blue.bmp"));
    matte.show(true);
    co_await settle();
    co_await windowPixels(app->hwnd, second);
    second.bmp(app->home / (stem + L"-orange.bmp"));
    auto compare = [&](int x, int y, const char *name) {
      auto a = at(first, x, y), b = at(second, x, y);
      report << name << " " << std::hex << a << " -> " << b << std::dec
             << std::endl;
      passed &= a != b;
      return std::pair{a, b};
    };
    report << (tuner ? "Tuner" : "Wizard") << (dark ? " dark" : " light")
           << std::endl;
    auto title = compare(int(.6 * first.width), int(22 * scale), "Title");
    auto page =
        compare(int(.6 * first.width), int(first.height - 26 * scale), "Page");
    passed &= title == page && (title.first & 255) > (title.first >> 16) &&
              (title.second >> 16) > (title.second & 255);
    for (auto name : {L"WizardPaper", L"BeforePaper", L"AfterPaper"}) {
      if (tuner == (S(name) == L"WizardPaper"))
        continue;
      auto border = app->template get<Controls::Border>(name);
      auto pt = border.TransformToVisual(root).TransformPoint({0, 0});
      int l = int((pt.X + 10) * scale), t = int((pt.Y + 8) * scale);
      int r = std::min(int((pt.X + border.ActualWidth() - 10) * scale),
                       first.width - int(52 * scale));
      int b = int((pt.Y + border.ActualHeight() - 8) * scale);
      int changes = 0, solid = 0;
      unsigned bg = tuner && dark ? 0x202020u : 0xffffffu;
      for (int y = t; y < b; ++y)
        for (int x = l; x < r; ++x) {
          unsigned a = at(first, x, y);
          changes += a != at(second, x, y);
          solid += a == bg;
        }
      report << "Sample " << (r - l) * (b - t) << " changed " << changes
             << " paper " << solid << std::endl;
      passed &= changes == 0 && solid > 1024;
    }
  }
  // Exercise the real XamlRoot constraint, not just an offscreen Measure.
  auto window = app->win.AppWindow();
  auto size = window.ClientSize();
  app->switchLanguage(yy::locale::Language::Traditional);
  root = app->root;
  nav = app->template get<Controls::NavigationView>(L"Nav");
  nav.SelectedItem(nav.MenuItems().GetAt(0));
  window.ResizeClient({int(660 * scale), int(550 * scale)});
  co_await settle();
  matte.show(false);
  co_await settle();
  auto last =
      nav.MenuItems().GetAt(3).template as<Controls::NavigationViewItem>();
  auto pos = last.TransformToVisual(root).TransformPoint({0, 0});
  const auto gap = root.ActualWidth() - window.TitleBar().RightInset() / scale -
                   pos.X - last.ActualWidth();
  report << "Compact width " << root.ActualWidth() << " nav "
         << nav.ActualWidth() << " last tab " << last.ActualWidth()
         << " remaining " << gap << std::endl;
  passed &= root.ActualWidth() <= 665 && !last.Icon() &&
            last.ActualWidth() > 0 && gap >= 40;
  yy::Image compact(1, 1);
  co_await windowPixels(app->hwnd, compact);
  compact.bmp(app->home / L"compact.bmp");
  window.ResizeClient(size);
  co_await settle();
  report << "Wide icons restored " << bool(last.Icon()) << std::endl;
  passed &= bool(last.Icon());
  if (!passed)
    throw std::runtime_error("Acrylic or solid paper check failed");
  report << "PASS" << std::endl;
}
} // namespace yy::window_test
