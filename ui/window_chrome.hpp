// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <DispatcherQueue.h>
#include <vector>
#include <memory>
#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <wincodec.h>
#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#pragma comment(lib, "CoreMessaging.lib")

namespace yy::chrome {
namespace Xaml = winrt::Microsoft::UI::Xaml;
namespace Backgrounds = winrt::Microsoft::UI::Composition::SystemBackdrops;
namespace Windowing = winrt::Microsoft::UI::Windowing;

// The window outlives the XAML tree, which is replaced on language changes.
// Keep exactly one Acrylic controller per HWND and a separate per-view binding.
class WindowChrome {
  winrt::Windows::System::DispatcherQueueController queue{nullptr};
  Backgrounds::DesktopAcrylicController controller{nullptr};
  Backgrounds::SystemBackdropConfiguration configuration{nullptr};
  Windowing::AppWindowTitleBar caption{nullptr};
  Xaml::FrameworkElement::ActualThemeChanged_revoker themeChanged;
  Xaml::Window::Activated_revoker activated;
  Xaml::Window::Closed_revoker closed;

  // Ink measurement is local to the XAML elements. Never read the desktop.
  struct Ink {
    double extent{}, scale{}, center{}, logoInset{};
    unsigned revision{};
  };
  static winrt::fire_and_forget measureInk(
      Xaml::Controls::NavigationView nav, Xaml::Controls::Image logo,
      std::shared_ptr<Ink> ink, unsigned revision) {
    try {
      // Allow the icon layout to settle before the first render.
      winrt::apartment_context ui;
      co_await winrt::resume_background();
      co_await ui;
      if (!nav.IsLoaded() || ink->revision != revision)
        co_return;
      auto bounds = [](auto const &bmp, auto const &pixels) {
        const int w = bmp.PixelWidth(), h = bmp.PixelHeight();
        std::pair<int, int> span{w, 0};
        auto p = pixels.data();
        // The selection underline and focus border are not label ink.
        for (int y = h / 4; y < h * 3 / 4; ++y)
          for (int x = 0; x < w; ++x)
            if (p[(y * w + x) * 4 + 3] >= 128) {
              span.first = std::min(span.first, x);
              span.second = std::max(span.second, x + 1);
            }
        return span;
      };
      Xaml::Media::Imaging::RenderTargetBitmap tabs, app;
      co_await tabs.RenderAsync(nav);
      auto pixels = co_await tabs.GetPixelsAsync();
      auto [l, r] = bounds(tabs, pixels);
      co_await app.RenderAsync(logo);
      auto mark = co_await app.GetPixelsAsync();
      auto edge = bounds(app, mark).second;
      if (!nav.IsLoaded() || ink->revision != revision || l >= r || edge <= 0)
        co_return;
      const double unit = nav.ActualWidth() / tabs.PixelWidth();
      if (r * unit > ink->extent + 1 || r * unit < ink->extent * .75)
        co_return;
      ink->center = (l + r) * unit / 2;
      ink->logoInset = logo.ActualWidth() * (1. - double(edge) / app.PixelWidth());
      nav.InvalidateArrange();
    } catch (winrt::hresult_error const &) {
      // Detached trees and unavailable surfaces retain the layout fallback.
    }
  }

  // WinUI paints both PointerOver and Pressed on the presenter's LayoutRoot.
  // Keep the native states, foreground, hit area and selection animation.
  static void fitTabFeedback(Xaml::Controls::NavigationViewItem const &item,
                             Xaml::Controls::Grid const &surface) {
    using Tree = Xaml::Media::VisualTreeHelper;
    using Grid = Xaml::Controls::Grid;
    if (!Tree::GetChildrenCount(item))
      return;
    auto outer = Tree::GetChild(item, 0).try_as<Grid>();
    if (!outer)
      return;
    auto presenter = outer.FindName(L"NavigationViewItemPresenter").try_as<Xaml::FrameworkElement>();
    if (!presenter || !Tree::GetChildrenCount(presenter))
      return;
    auto plate = Tree::GetChild(presenter, 0).try_as<Grid>();
    if (!plate || plate.Name() != L"LayoutRoot" || plate.Height() == surface.Height())
      return;
    // Move horizontal margin inside the fill so the label keeps its position.
    auto margin = plate.Margin();
    const auto shift = (presenter.ActualHeight() - surface.Height()) / 2 - margin.Bottom;
    plate.Padding({margin.Left, 0, margin.Right, 0});
    plate.Margin({0, 0, 0, 0});
    plate.Height(surface.Height());
    plate.CornerRadius(item.CornerRadius());
    outer.Background(Xaml::Media::SolidColorBrush(winrt::Windows::UI::Color{}));
    if (auto indicator = plate.FindName(L"SelectionIndicatorGrid").try_as<Grid>()) {
      Xaml::Media::TranslateTransform anchor;
      anchor.Y(shift);
      indicator.RenderTransform(anchor);
    }
  }

  static void bindTabGestures(Xaml::Controls::ScrollViewer const &strip,
                              Xaml::Controls::NavigationView const &nav) {
    using namespace Xaml::Controls;
    using namespace Xaml::Input;
    using Args = PointerRoutedEventArgs;
    struct Pan {
      uint32_t id{};
      float x{}, y{};
      double offset{};
      bool active{}, dragging{}, scroll{};
    };
    auto state = std::make_shared<Pan>();
    auto weak = winrt::make_weak(nav);
    auto listen = [&](auto event, auto callback) {
      strip.AddHandler(event, winrt::box_value(PointerEventHandler(callback)), true);
    };
    listen(Xaml::UIElement::PointerPressedEvent(), [state](auto const &sender, Args const &e) {
      auto port = sender.template as<ScrollViewer>();
      auto p = e.GetCurrentPoint(port);
      if (!p.Properties().IsLeftButtonPressed() || (state->active && state->dragging))
        return;
      bool scroll = port.ScrollableWidth() > 1;
      // Let the native ScrollViewer pan on direct touch when it overflows.
      if (scroll && e.Pointer().PointerDeviceType() == winrt::Microsoft::UI::Input::PointerDeviceType::Touch)
        return;
      *state = {e.Pointer().PointerId(), p.Position().X, p.Position().Y,
                port.HorizontalOffset(), true, false, scroll};
    });
    listen(Xaml::UIElement::PointerMovedEvent(), [state](auto const &sender, Args const &e) {
      if (!state->active || state->id != e.Pointer().PointerId())
        return;
      auto port = sender.template as<ScrollViewer>();
      auto p = e.GetCurrentPoint(port);
      float dx = p.Position().X - state->x;
      if (!state->dragging) {
        if (std::abs(dx) < 7 || std::abs(dx) < std::abs(p.Position().Y - state->y))
          return;
        // A pressed NavigationViewItem holds capture until it detects a
        // cancellation. Transfer that capture only after horizontal intent.
        auto source = e.OriginalSource().try_as<Xaml::DependencyObject>();
        while (source && source != port) {
          auto element = source.try_as<Xaml::UIElement>();
          if (element && element.PointerCaptures() && element.PointerCaptures().Size())
            element.ReleasePointerCapture(e.Pointer());
          source = Xaml::Media::VisualTreeHelper::GetParent(source);
        }
        state->dragging = port.CapturePointer(e.Pointer());
        if (!state->dragging)
          return;
      }
      if (state->scroll)
        port.ChangeView(std::clamp(state->offset - dx, 0., port.ScrollableWidth()), nullptr, nullptr, true);
      e.Handled(true);
    });
    listen(Xaml::UIElement::PointerReleasedEvent(), [state, weak](auto const &sender, Args const &e) {
      if (!state->active || state->id != e.Pointer().PointerId())
        return;
      auto pan = *state;
      *state = {};
      if (!pan.dragging)
        return;
      auto port = sender.template as<ScrollViewer>();
      float dx = e.GetCurrentPoint(port).Position().X - pan.x;
      e.Handled(true);
      port.ReleasePointerCapture(e.Pointer());
      if (pan.scroll || std::abs(dx) < 36)
        return;
      if (auto view = weak.get()) {
        uint32_t index{};
        auto items = view.MenuItems();
        if (items.IndexOf(view.SelectedItem(), index)) {
          int target = std::clamp(int(index) + (dx < 0 ? 1 : -1), 0, int(items.Size()) - 1);
          view.SelectedItem(items.GetAt(target));
        }
      }
    });
    auto cancel = [state](auto const &, Args const &e) {
      if (state->id == e.Pointer().PointerId())
        *state = {};
    };
    listen(Xaml::UIElement::PointerCanceledEvent(), cancel);
    listen(Xaml::UIElement::PointerCaptureLostEvent(), [state](auto const &sender, Args const &e) {
      if (sender == e.OriginalSource() && state->id == e.Pointer().PointerId())
        *state = {};
    });
    nav.SelectionChanged([](NavigationView const &view, auto const &) {
      view.InvalidateArrange();
      if (auto item = view.SelectedItem().try_as<NavigationViewItem>(); item && item.IsLoaded())
        item.StartBringIntoView();
    });
  }

  void applyTheme(Xaml::FrameworkElement const &root) {
    const bool dark = root.ActualTheme() == Xaml::ElementTheme::Dark;
    if (configuration)
      configuration.Theme(dark ? Backgrounds::SystemBackdropTheme::Dark
                               : Backgrounds::SystemBackdropTheme::Light);
    if (caption)
      caption.PreferredTheme(dark ? Windowing::TitleBarTheme::Dark
                                  : Windowing::TitleBarTheme::Light);
  }
  void detach() {
    themeChanged.revoke();
    activated.revoke();
    if (controller) {
      controller.Close();
      controller = nullptr;
    }
    configuration = nullptr;
    caption = nullptr;
  }
  // Reuse the executable's full-color icon without adding a file dependency
  // to the unpackaged XAML reader.
  static Xaml::Media::Imaging::WriteableBitmap iconSource(HICON icon) {
    winrt::com_ptr<IWICImagingFactory> factory =
        winrt::create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    winrt::com_ptr<IWICBitmap> source;
    winrt::check_hresult(factory->CreateBitmapFromHICON(icon, source.put()));
    winrt::com_ptr<IWICBitmapSource> converted;
    winrt::check_hresult(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA,
                                                source.get(), converted.put()));
    UINT w = 0, h = 0;
    winrt::check_hresult(converted->GetSize(&w, &h));
    Xaml::Media::Imaging::WriteableBitmap image(w, h);
    auto bytes = image.PixelBuffer();
    winrt::check_hresult(
        converted->CopyPixels(nullptr, w * 4, bytes.Capacity(), bytes.data()));
    image.Invalidate();
    return image;
  }

public:
  void initialize(Xaml::Window const &window) {
    if (Windowing::AppWindowTitleBar::IsCustomizationSupported()) {
      window.ExtendsContentIntoTitleBar(true);
      caption = window.AppWindow().TitleBar();
      caption.PreferredHeightOption(Windowing::TitleBarHeightOption::Tall);
      const winrt::Windows::UI::Color clear{0, 0, 0, 0};
      caption.ButtonBackgroundColor(clear);
      caption.ButtonInactiveBackgroundColor(clear);
    }
    closed = window.Closed(winrt::auto_revoke,
                           [this](auto const &, auto const &) { detach(); });
    if (!Backgrounds::DesktopAcrylicController::IsSupported())
      return;
    try {
      if (!winrt::Windows::System::DispatcherQueue::GetForCurrentThread()) {
        DispatcherQueueOptions options{sizeof(DispatcherQueueOptions),
                                       DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
        winrt::check_hresult(CreateDispatcherQueueController(
            options, reinterpret_cast<PDISPATCHERQUEUECONTROLLER *>(
                         winrt::put_abi(queue))));
      }
      configuration = Backgrounds::SystemBackdropConfiguration();
      configuration.IsInputActive(false);
      controller = Backgrounds::DesktopAcrylicController();
      controller.Kind(Backgrounds::DesktopAcrylicKind::Thin);
      if (!controller.AddSystemBackdropTarget(
              window.as<winrt::Microsoft::UI::Composition::
                            ICompositionSupportsSystemBackdrop>()))
        throw winrt::hresult_error(E_FAIL);
      controller.SetSystemBackdropConfiguration(configuration);
      activated = window.Activated(
          winrt::auto_revoke,
          [this](auto const &, Xaml::WindowActivatedEventArgs const &args) {
            configuration.IsInputActive(
                args.WindowActivationState() !=
                Xaml::WindowActivationState::Deactivated);
          });
    } catch (winrt::hresult_error const &) {
      if (controller)
        controller.Close();
      controller = nullptr;
      configuration = nullptr;
    }
  }
  bool hasAcrylic() const { return bool(controller); }
  void attach(Xaml::Window const &window, Xaml::FrameworkElement const &root,
              HICON icon) {
    themeChanged.revoke();
    auto bar = root.FindName(L"WindowHeader").as<Xaml::Controls::TitleBar>();
    auto nav = root.FindName(L"Nav").as<Xaml::Controls::NavigationView>();
    auto strip = root.FindName(L"TabStrip").as<Xaml::Controls::ScrollViewer>();
    auto track = root.FindName(L"TabTrack").as<Xaml::Controls::Canvas>();
    auto surface = root.FindName(L"TabSurface").as<Xaml::Controls::Grid>();
    auto selection = root.FindName(L"TabSelection").as<Xaml::Controls::StackPanel>();
    auto icons = std::vector<Xaml::Controls::IconElement>{};
    for (auto item : nav.MenuItems()) {
      auto tab = item.as<Xaml::Controls::NavigationViewItem>();
      icons.push_back(tab.Icon());
      tab.CornerRadius(selection.CornerRadius());
      tab.Loaded([rail = winrt::make_weak(surface)](auto const &sender, auto const &) {
        if (auto group = rail.get())
          fitTabFeedback(sender.template as<Xaml::Controls::NavigationViewItem>(), group);
      });
    }
    auto logo = root.FindName(L"HeaderIcon").as<Xaml::Controls::Image>();
    auto input = winrt::Microsoft::UI::Input::InputNonClientPointerSource::GetForWindowId(
        window.AppWindow().Id());
    // LeftHeader is outside TitleBar's centered presenter. Position the
    // viewport, not the visual contents, so input and clipping agree.
    nav.LayoutUpdated([weak = winrt::make_weak(nav), host = winrt::make_weak(bar),
                       port = winrt::make_weak(strip), canvas = winrt::make_weak(track),
                       rail = winrt::make_weak(surface), segment = winrt::make_weak(selection),
                       image = winrt::make_weak(logo), ink = std::make_shared<Ink>(), input, buttons = caption, icons = std::move(icons), compact = false]
                      (auto const &, auto const &) mutable {
      using namespace Xaml::Controls;
      auto view = weak.get();
      auto header = host.get();
      auto scroll = port.get();
      auto line = canvas.get();
      if (!view || !header || !scroll || !line || !header.IsLoaded())
        return;
      auto scale = header.XamlRoot().RasterizationScale();
      double left = buttons ? buttons.LeftInset() / scale : 0;
      double right = buttons ? buttons.RightInset() / scale : 0;
      auto mark = image.get();
      if (!mark || !mark.IsLoaded())
        return;
      const auto iconEdge = mark.TransformToVisual(header).TransformPoint({0, 0}).X +
                            mark.ActualWidth();
      const double start = std::max(left, iconEdge);
      const double end = header.ActualWidth() - right;
      if (end <= start)
        return;
      const double available = end - start;
      const bool narrow = available < 590;
      auto items = view.MenuItems();
      if (compact != narrow) {
        compact = narrow;
        for (uint32_t i = 0; i < items.Size(); ++i)
          items.GetAt(i).as<NavigationViewItem>().Icon(narrow ? nullptr : icons[i]);
        return;
      }
      auto first = items.GetAt(0).as<NavigationViewItem>();
      auto last = items.GetAt(items.Size() - 1).as<NavigationViewItem>();
      if (!first.IsLoaded() || !last.IsLoaded() || last.ActualWidth() == 0)
        return;
      // Ignore the NavigationView overflow button's trailing reservation.
      auto parent = Xaml::Media::VisualTreeHelper::GetParent(last).as<Xaml::UIElement>();
      double origin = parent.TransformToVisual(view).TransformPoint({0, 0}).X;
      double extent = 2 * origin + first.ActualOffset().x +
                      last.ActualOffset().x + last.ActualWidth();
      if (extent <= 0 || extent > view.ActualWidth() + 1)
        return;
      // The two surfaces travel with the scroll content. Keep them outside
      // NavigationView so ink measurement sees only the native labels/icons.
      auto group = rail.get();
      auto active = segment.get();
      if (group && active) {
        const double firstX = origin + first.ActualOffset().x;
        const double span = extent - 2 * firstX;
        const double top = (line.ActualHeight() - group.Height()) / 2;
        if (Canvas::GetLeft(group) != firstX)
          Canvas::SetLeft(group, firstX);
        if (Canvas::GetTop(group) != top)
          Canvas::SetTop(group, top);
        if (group.Width() != span)
          group.Width(span);
        auto tab = view.SelectedItem().try_as<NavigationViewItem>();
        if (tab && tab.IsLoaded() && tab.ActualWidth() > 0) {
          const auto offset = tab.ActualOffset().x - first.ActualOffset().x;
          if (active.Margin().Left != offset)
            active.Margin({offset, 0, 0, 0});
          if (active.Width() != tab.ActualWidth())
            active.Width(tab.ActualWidth());
        }
      }
      double width = std::min(extent, std::max(1., available - 58));
      const bool alignLeft = narrow || extent + 96 > available;
      double x = start + 10;
      if (!alignLeft) {
        if (ink->extent != extent || ink->scale != scale) {
          ink->extent = extent;
          ink->scale = scale;
          ink->center = extent / 2;
          measureInk(view, mark, ink, ++ink->revision);
        }
        // Windows 11 draws a 10 DIP minimize stroke (20 physical pixels
        // at 200%). Its button width follows the current system inset.
        const double buttonWidth = right / 3;
        const double stroke = std::round(10 * scale) / scale;
        const double minimizeLeft = end + std::max(0., (buttonWidth - stroke) / 2);
        const double mid = (start - ink->logoInset + minimizeLeft) / 2;
        x = std::clamp(mid - ink->center, start, end - width - 48);
      }
      if (std::abs(line.Width() - extent) > .25)
        line.Width(extent);
      if (std::abs(scroll.Width() - width) > .25)
        scroll.Width(width);
      if (std::abs(scroll.Margin().Left - x) > .25)
        scroll.Margin({float(x), 0, 0, 0});
      // Reserve only the visible strip for input. The rest of the title bar
      // stays draggable and the OS owns the caption buttons. Rects are pixels.
      using Kind = winrt::Microsoft::UI::Input::NonClientRegionKind;
      auto pt = scroll.TransformToVisual(header).TransformPoint({0, 0});
      auto px = [scale](double dip) { return int(std::lround(dip * scale)); };
      winrt::Windows::Graphics::RectInt32 hit{px(pt.X), px(pt.Y),
          px(scroll.ActualWidth()), px(scroll.ActualHeight())};
      if (buttons && hit.Width > 0 && hit.Height > 0) {
        auto current = input.GetRegionRects(Kind::Passthrough);
        if (current.size() != 1 || current[0] != hit)
          input.SetRegionRects(Kind::Passthrough, {hit});
      }
    });
    try {
      bindTabGestures(strip, nav);
    } catch (winrt::hresult_error const &e) {
      throw winrt::hresult_error(e.code(), L"Cannot bind tab gestures: " + e.message());
    }
    if (icon)
      root.FindName(L"HeaderIcon")
          .as<Xaml::Controls::Image>()
          .Source(iconSource(icon));
    if (caption)
      window.SetTitleBar(bar);
    root.FindName(L"BackdropFallback")
        .as<Xaml::UIElement>()
        .Visibility(controller ? Xaml::Visibility::Collapsed
                               : Xaml::Visibility::Visible);
    applyTheme(root);
    themeChanged = root.ActualThemeChanged(
        winrt::auto_revoke, [this](Xaml::FrameworkElement const &sender,
                                   auto const &) { applyTheme(sender); });
  }
};
} // namespace yy::chrome
