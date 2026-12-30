// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "locale.hpp"
#include <functional>
#include <string>
#include <vector>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.Collections.h>

namespace yy::tray {
inline winrt::Microsoft::UI::Xaml::Controls::MenuFlyout
makeMenu(const std::vector<std::wstring> &profiles, int selected,
         [[maybe_unused]] bool enabled, [[maybe_unused]] bool macInstalled,
         std::function<void(int)> invoke) {
  using namespace winrt::Microsoft::UI::Xaml::Controls;
  MenuFlyout menu;
  const auto items = menu.Items();
  auto click = [&](int id) {
    return [invoke, id](auto const &, auto const &) { invoke(id); };
  };
  auto command = [&](int id, const wchar_t *text, bool available = true) {
    MenuFlyoutItem item;
    item.Text(text);
    item.IsEnabled(available);
    item.Click(click(id));
    items.Append(item);
  };

  MenuFlyoutSubItem choices;
  choices.Text(tr(L"配置文件"));
  choices.IsEnabled(!profiles.empty());
  const auto options = choices.Items();
  for (size_t i = 0; i < profiles.size(); ++i) {
    RadioMenuFlyoutItem option;
    option.Text(profiles[i]);
    option.GroupName(L"YeyeType.TrayProfile");
    option.IsChecked(selected == static_cast<int>(i));
    option.Click(click(100 + static_cast<int>(i)));
    options.Append(option);
  }
  items.Append(choices);
  items.Append(MenuFlyoutSeparator{});
#ifdef YY_MACTYPE_X64
  command(2, tr(macInstalled ? L"打开向导" : L"下载 MacType"));
#else
  ToggleMenuFlyoutItem toggle;
  toggle.Text(tr(L"启用字体渲染"));
  toggle.IsChecked(enabled);
  toggle.Click(click(1));
  items.Append(toggle);
  command(2, tr(L"重新启动渲染"), enabled);
#endif
  items.Append(MenuFlyoutSeparator{});
  command(3, tr(L"打开 YeyeType"));
  command(4, tr(L"完全退出"));
  return menu;
}
} // namespace yy::tray
