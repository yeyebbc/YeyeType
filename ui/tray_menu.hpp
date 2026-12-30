// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "tray_items.hpp"
#include <algorithm>
#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>

namespace yy::tray {
namespace Xaml = winrt::Microsoft::UI::Xaml;
namespace Windowing = winrt::Microsoft::UI::Windowing;

// The flyout has its own popup HWND. Its XAML root needs an active window,
// but the manager may be hidden, reclaimed or on a different monitor.
class Host {
  Xaml::Window window{nullptr};
  Xaml::Controls::Grid anchor{nullptr};
  Xaml::Controls::MenuFlyout menu{nullptr};
  HWND hwnd{};
  winrt::event_token closed{}, closing{}, loaded{}, activated{};
  bool opened{};
  ULONGLONG releaseAt{};

  void present() {
    auto root = anchor.XamlRoot();
    if (!root) throw std::runtime_error("Tray anchor not attached");
    menu.XamlRoot(root);
    menu.ShouldConstrainToRootBounds(false);
    Xaml::Controls::Primitives::FlyoutShowOptions options;
    options.Position(winrt::Windows::Foundation::Point{0, 0});
    menu.ShowAt(anchor, options);
  }

  void create() {
    window = Xaml::Window();
    winrt::check_hresult(window.as<IWindowNative>()->get_WindowHandle(&hwnd));
    auto app = window.AppWindow();
    app.IsShownInSwitchers(false);
    auto presenter = app.Presenter().as<Windowing::OverlappedPresenter>();
    presenter.IsResizable(false);
    presenter.IsMaximizable(false);
    presenter.IsMinimizable(false);
    presenter.SetBorderAndTitleBar(false, false);
    presenter.IsAlwaysOnTop(true);
    auto style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (style | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW);
    // Clip just the anchor, never the separate MenuFlyout popup. No large
    // transparent backing surface or input overlay on the user's desktop.
    auto region = CreateRectRgn(0, 0, 0, 0);
    if (!region || !SetWindowRgn(hwnd, region, FALSE)) {
      if (region) DeleteObject(region);
      winrt::throw_hresult(E_FAIL);
    }
    anchor = Xaml::Controls::Grid();
    window.Content(anchor);
    activated = window.Activated([this](auto const &, Xaml::WindowActivatedEventArgs const &args) {
      if (args.WindowActivationState() == Xaml::WindowActivationState::Deactivated)
        dismiss();
    });
    closing = app.Closing([this](auto const &, auto const &args) {
      args.Cancel(true);
      dismiss();
    });
  }

public:
  HWND windowHandle() const { return hwnd; }
  auto flyout() const { return menu; }
  bool isOpen() const { return opened; }
  bool expired() const { return !opened && GetTickCount64() >= releaseAt; }

  void open(POINT pt, Xaml::ElementTheme theme, Xaml::Controls::MenuFlyout const &next,
            HWND manager, UINT iconId, UINT_PTR timer, UINT delay,
            std::function<void()> failed) {
    if (!window) create();
    KillTimer(manager, timer);
    anchor.RequestedTheme(theme);
    menu = next;
    closed = menu.Closed([this, manager, iconId, timer, delay](auto const &, auto const &) {
      opened = false;
      const bool returnFocus = GetForegroundWindow() == hwnd;
      ShowWindow(hwnd, SW_HIDE);
      if (returnFocus && iconId) {
        NOTIFYICONDATAW icon{sizeof(icon)};
        icon.hWnd = manager;
        icon.uID = iconId;
        Shell_NotifyIconW(NIM_SETFOCUS, &icon);
      }
      menu.Closed(closed);
      menu = nullptr;
      releaseAt = GetTickCount64() + delay;
      SetTimer(manager, timer, delay, nullptr);
    });
    // Move before showing so WinUI obtains the target monitor's raster scale.
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &info)) {
      const auto &work = info.rcWork;
      pt.x = std::clamp(pt.x, work.left, work.right - 4);
      pt.y = std::clamp(pt.y, work.top, work.bottom - 4);
    }
    winrt::check_bool(SetWindowPos(hwnd, HWND_TOPMOST, pt.x, pt.y, 4, 4,
                                  SWP_NOACTIVATE | SWP_FRAMECHANGED));
    opened = true;
    const bool ready = anchor.IsLoaded();
    if (!ready) {
      loaded = anchor.Loaded([this, failed](auto const &, auto const &) {
        anchor.Loaded(loaded);
        loaded = {};
        try { present(); }
        catch (...) { failed(); }
      });
    }
    window.Activate();
    SetForegroundWindow(hwnd);
    if (ready) present();
  }
  void dismiss() {
    if (menu && opened && menu.IsOpen()) menu.Hide();
  }
  void release() {
    if (anchor && loaded.value) {
      anchor.Loaded(loaded);
      loaded = {};
    }
    if (menu) {
      menu.Closed(closed);
      if (menu.IsOpen()) menu.Hide();
      menu = nullptr;
    }
    opened = false;
    if (window) {
      window.Activated(activated);
      window.AppWindow().Closing(closing);
      window.Close();
      window = nullptr;
    }
    anchor = nullptr;
    hwnd = nullptr;
  }
};
} // namespace yy::tray
