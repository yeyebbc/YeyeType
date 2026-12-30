// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <array>
#include <d2d1effects.h>
#include <windows.graphics.effects.interop.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Xaml.Hosting.h>
#include <winrt/Windows.Graphics.Effects.h>

namespace yy::edges {
namespace C = winrt::Microsoft::UI::Composition;
namespace X = winrt::Microsoft::UI::Xaml;
namespace FX = winrt::Windows::Graphics::Effects;
namespace ABI_FX = ABI::Windows::Graphics::Effects;
using Preview = X::Hosting::ElementCompositionPreview;
using View = X::Controls::ScrollViewer;
using Point = winrt::Windows::Foundation::Numerics::float2;

// Describe the standard D2D effect directly, without a Win2D runtime.
struct Gaussian : winrt::implements<Gaussian, FX::IGraphicsEffect,
                                    FX::IGraphicsEffectSource,
                                    ABI_FX::IGraphicsEffectD2D1Interop> {
  C::CompositionEffectSourceParameter source{L"Content"};
  float sigma;
  winrt::hstring name{L"Blur"};
  explicit Gaussian(float s) : sigma(s) {}
  winrt::hstring Name() const { return name; }
  void Name(winrt::hstring const &s) { name = s; }
  HRESULT __stdcall GetEffectId(GUID *id) noexcept final {
    *id = CLSID_D2D1GaussianBlur;
    return S_OK;
  }
  HRESULT __stdcall GetNamedPropertyMapping(
      LPCWSTR, UINT *,
      ABI_FX::GRAPHICS_EFFECT_PROPERTY_MAPPING *) noexcept final {
    return E_INVALIDARG;
  }
  HRESULT __stdcall GetPropertyCount(UINT *n) noexcept final {
    *n = 3;
    return S_OK;
  }
  HRESULT __stdcall
  GetProperty(UINT i,
              ABI::Windows::Foundation::IPropertyValue **p) noexcept final {
    try {
      using P = winrt::Windows::Foundation::PropertyValue;
      if (i > 2)
        return E_INVALIDARG;
      auto value =
          i == 0 ? P::CreateSingle(sigma)
                 : P::CreateUInt32(
                       i == 1 ? unsigned(D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED)
                              : unsigned(D2D1_BORDER_MODE_HARD));
      return winrt::get_unknown(value)->QueryInterface(IID_PPV_ARGS(p));
    } catch (...) {
      return winrt::to_hresult();
    }
  }
  HRESULT __stdcall GetSourceCount(UINT *n) noexcept final {
    *n = 1;
    return S_OK;
  }
  HRESULT __stdcall
  GetSource(UINT i, ABI_FX::IGraphicsEffectSource **p) noexcept final {
    if (i)
      return E_INVALIDARG;
    return winrt::get_unknown(source)->QueryInterface(IID_PPV_ARGS(p));
  }
};

struct ProgressiveBlurEdge {
  static constexpr float band = 32;
  static constexpr float tunerTop = 44;
  static constexpr std::array<float, 4> radii{1.5f, 4, 9, 16};
  struct Strip {
    C::ContainerVisual visual{nullptr};
    bool blurred{};
    float strength{}, fraction{};
    std::vector<C::CompositionLinearGradientBrush> masks;
  };
  struct Region {
    int page;
    bool horizontal;
    bool title() const { return horizontal && page == 1; }
    View view;
    X::FrameworkElement paper;
    bool startOnly{};
    std::array<Strip, 2> strips{};
    Point size{}, origin{};
    C::InsetClip clip{nullptr};
    C::CompositionClip original{nullptr};
    float start{}, end{};
    X::Thickness margin{}, padding{};
    float above{}, below{};
  };
  std::vector<Region> regions;
  std::vector<View::ViewChanged_revoker> changes;
  X::FrameworkElement host{nullptr};
  C::Compositor compositor{nullptr};
  C::ContainerVisual layer{nullptr};
  std::array<C::CompositionEffectFactory, 4> factories{nullptr, nullptr,
                                                       nullptr, nullptr};
  winrt::Windows::UI::ViewManagement::AccessibilitySettings accessibility;
  winrt::Windows::UI::ViewManagement::UISettings settings;
  X::FrameworkElement::LayoutUpdated_revoker layout;
  winrt::Windows::UI::ViewManagement::UISettings::
      AdvancedEffectsEnabledChanged_revoker effectsChanged;
  winrt::Windows::UI::ViewManagement::AccessibilitySettings::
      HighContrastChanged_revoker contrastChanged;
  int page{};
  bool enabled{true}, supported{}, fast{}, disabled{}, dark{}, advanced{};
  winrt::hresult error{};
  float scale{}, coverage{.8f};
  bool suspended{};
  void releaseSurfaces() {
    // Leave the scroll hosts and their offsets intact while hidden.
    for (auto &region : regions) reset(region);
    for (auto &factory : factories) factory = nullptr;
    scale = 0;
  }
  void clear() {
    for (auto &region : regions) {
      reset(region);
      underlap(region, false);
    }
  }
  void attach(X::FrameworkElement const &root) {
    layout.revoke();
    clear();
    changes.clear();
    regions.clear();
    page = 0;
    host = root.FindName(L"EdgeLayer").as<X::FrameworkElement>();
    compositor = Preview::GetElementVisual(host).Compositor();
    layer = compositor.CreateContainerVisual();
    Preview::SetElementChildVisual(host, layer);
    auto add = [&](int index, auto id, const wchar_t *paper = nullptr, bool horizontal = false) {
      auto view = root.FindName(id).as<View>();
      const auto slot = regions.size();
      changes.push_back(
          view.ViewChanged(winrt::auto_revoke, [this, slot](auto &&, auto &&) {
            if (slot >= regions.size() || (disabled && !regions[slot].title()))
              return;
            auto &region = regions[slot];
            // The compositor tracks the scrolling visual without CPU updates
            // between the two edge ramps.
            if (!region.paper && region.strips[0].strength == 1 &&
                region.strips[1].strength == 1) {
              auto &scroller = region.view;
              auto pos = region.horizontal ? scroller.HorizontalOffset()
                                         : scroller.VerticalOffset();
              auto range = region.horizontal ? scroller.ScrollableWidth()
                                           : scroller.ScrollableHeight();
              if (pos >= band && range - pos >= band)
                return;
            }
            refresh();
          }));
      regions.push_back(
          {index, horizontal, view,
           paper ? root.FindName(paper).as<X::FrameworkElement>() : nullptr});
    };
    add(0, L"Wizard", L"WizardPaper");
    add(1, L"Parameters");
    add(1, L"PreviewScroll", L"ProofPair");
    // The reset action follows the proofs and can be partially visible.
    regions.back().startOnly = true;
    add(3, L"Settings");
    add(-1, L"TabStrip", nullptr, true);
    add(1, L"TitleScroll", nullptr, true);
    // Matching text insets preserve the scroll range and the resting origin.
    auto &title = regions.back();
    title.above = float(-title.view.Margin().Left);
    title.below = float(-title.view.Margin().Right);
    auto invalidate = [weak = winrt::make_weak(root),
                       queue = root.DispatcherQueue()](auto &&, auto &&) {
      queue.TryEnqueue([weak] {
        if (auto element = weak.get())
          element.InvalidateArrange();
      });
    };
    // Desktop Windows may expose the property but reject event registration.
    // WM_SETTINGCHANGE on the host also schedules a refresh.
    try {
      effectsChanged = settings.AdvancedEffectsEnabledChanged(
          winrt::auto_revoke, invalidate);
    } catch (winrt::hresult_error const &) {
    }
    try {
      contrastChanged =
          accessibility.HighContrastChanged(winrt::auto_revoke, invalidate);
    } catch (winrt::hresult_error const &) {
    }
    layout = root.LayoutUpdated(winrt::auto_revoke,
                                [this](auto &&, auto &&) { refresh(); });
  }
  void select(int index) {
    page = index;
    refresh();
  }
#ifdef YEYETYPE_ACRYLIC_PROBE
  void setEnabled(bool on) {
    enabled = on;
    refresh();
  }
#endif
  void configure() {
    if (disabled && (page == 2 || !enabled))
      return;
    bool hc = accessibility.HighContrast();
    auto dpi = float(host.XamlRoot().RasterizationScale());
    bool night = host.ActualTheme() == X::ElementTheme::Dark;

    bool effects = settings.AdvancedEffectsEnabled() && enabled;
    bool allow = effects && !hc && page != 2;
    if (disabled != !allow || scale != dpi || dark != night ||
        effects != advanced) {
      advanced = effects;
      clear();
      scale = dpi;
      dark = night;
      disabled = !allow;
      if (!allow)
        return;
      auto fill = host.as<X::Controls::Grid>()
                      .Tag()
                      .try_as<X::Media::SolidColorBrush>();
      if (fill)
        coverage = std::min(.98f, fill.Color().A / 255.f);
      C::CompositionCapabilities caps;
      supported = caps.AreEffectsSupported() && advanced;
      fast = caps.AreEffectsFast();
      if (!supported || !fast || factories[0])
        return;
      try {
        for (size_t i = 0; i < radii.size(); ++i)
          factories[i] =
              compositor.CreateEffectFactory(winrt::make<Gaussian>(radii[i]));
      } catch (...) {
        error = winrt::to_hresult();
        supported = false;
        for (auto &factory : factories)
          factory = nullptr;
      }
    }
  }
  using Presenter = X::Controls::ScrollContentPresenter;
  static Presenter findPresenter(X::DependencyObject const &node) {
    using Tree = X::Media::VisualTreeHelper;
    if (auto p = node.try_as<Presenter>())
      return p;
    for (int i = 0; i < Tree::GetChildrenCount(node); ++i)
      if (auto p = findPresenter(Tree::GetChild(node, i)))
        return p;
    return nullptr;
  }
  // Grow both the viewport and its content by the same amount. Existing
  // offsets, the scroll range and the resting positions stay unchanged.
  bool underlap(Region &r, bool active) {
    if (r.horizontal || active == (r.above > 0))
      return false;
    auto content = r.view.Content().as<X::Controls::StackPanel>();
    if (active) {
      r.margin = r.view.Margin();
      r.padding = content.Padding();
    }
    r.above = active ? (r.page == 1 ? tunerTop : band) : 0;
    r.below = !active ? 0 : r.page == 1 && !r.paper ? band : 0;
    auto margin = r.margin, padding = r.padding;
    margin.Top -= r.above;
    margin.Bottom -= r.below;
    padding.Top += r.above;
    padding.Bottom += r.below;
    content.Padding(padding);
    r.view.Margin(margin);
    return true;
  }
  void reset(Region &r) {
    if (r.clip) {
      auto visual = Preview::GetElementVisual(r.view);
      if (visual.Clip() == r.clip)
        visual.Clip(r.original);
      r.start = r.end = 0;
      r.clip = nullptr;
      r.original = nullptr;
    }
    for (auto &s : r.strips)
      if (s.visual) {
        layer.Children().Remove(s.visual);
        s = {};
      }
  }
  // Repaint just the clipped part of the scroll presenter. Every source
  // retains its alpha, so transparent pixels reveal the real Desktop Acrylic.
  void build(Region &r, unsigned side, bool blur) {
    bool horizontal = r.horizontal;
    bool tail = side != 0;
    auto along = [&](float n) {
      return horizontal ? Point{n, 0} : Point{0, n};
    };
    float total = horizontal ? r.size.x : r.size.y;
    float depth = std::min(band + (tail ? r.below : r.above) * .5f, total / 3);
    float pad = std::min(48.f, total - depth);
    // Give the Gaussian an alpha-zero apron across the direction of travel.
    // A surface ending at x=0 would clamp the left edge of every card.
    auto apron = horizontal ? Point{0, r.title() && blur ? std::min(3 * radii.back(), r.origin.y) : 0.f}
                            : Point{std::min(3 * radii.back(), r.origin.x), 0};
    auto size = r.size - along(total - depth) + apron + apron;
    auto panel = compositor.CreateContainerVisual();
    auto pos = r.origin - apron + along(tail ? total - depth : 0);
    panel.Size(size);
    panel.Offset({pos.x, pos.y, 0});
    panel.Clip(compositor.CreateInsetClip());
    auto presenter = findPresenter(r.view);
    if (!presenter)
      return;
    auto surface = compositor.CreateVisualSurface();
    surface.SourceVisual(Preview::GetElementVisual(presenter));
    surface.SourceSize(size + along(pad));
    surface.SourceOffset(along(tail ? total - depth - pad : 0) - apron);
    auto content = compositor.CreateSurfaceBrush(surface);
    Strip s;
    s.visual = panel;
    s.blurred = blur;
    s.fraction = depth / (depth + pad);
    // Crossfade adjacent radii with a single, smooth falloff. Compensate
    // the lower layer for source-over attenuation by the upper layer.
    auto paint = [&](C::CompositionBrush const &brush, unsigned index) {
      auto g = compositor.CreateLinearGradientBrush();
      constexpr int steps = 40;
      for (int k = 0; k <= steps; ++k) {
        float u = float(k) / steps;
        float fade = 1 - u * u * (3 - 2 * u);
        float alpha = fade;
        if (blur) {
          // Ease into the first blur so the transition does not draw a seam
          // across straight stems. Keep explicit zero stops on both sides.
          float phase = r.title() ? (1 - fade) * radii.size() : u * (radii.size() + 1);
          float delta = phase - index;
          if (!r.title() && std::abs(delta) > 1.01f)
            continue;
          alpha *= std::max(0.f, 1 - std::abs(delta));
          if (delta > 0 && delta < 1 && index < radii.size())
            alpha /= 1 - coverage * fade * delta;
        }
        uint8_t a = static_cast<uint8_t>(
            std::lround(std::clamp(alpha, 0.f, 1.f) * 255));
        g.ColorStops().Append(
            compositor.CreateColorGradientStop(u, {a, 255, 255, 255}));
      }
      auto mask = compositor.CreateMaskBrush();
      mask.Source(brush);
      mask.Mask(g);
      auto v = compositor.CreateSpriteVisual();
      v.Size(size + along(pad));
      if (tail) {
        auto shift = along(-pad);
        v.Offset({shift.x, shift.y, 0});
      }
      v.Brush(mask);
      panel.Children().InsertAtTop(v);
      s.masks.push_back(g);
    };
    paint(content, 0);
    if (blur) {
      for (unsigned i = 0; i < radii.size(); ++i) {
        auto effect = factories[i].CreateBrush();
        effect.SetSourceParameter(L"Content", content);
        paint(effect, i + 1);
      }
    }
    layer.Children().InsertAtTop(panel);
    r.strips[side] = std::move(s);
  }
  void update(Region &r) {
    if (r.page >= 0 && r.page != page && !r.above && !r.horizontal)
      return;
    auto const &view = r.view;
    bool horizontal = r.horizontal;
    auto maximum =
        horizontal ? view.ScrollableWidth() : view.ScrollableHeight();
    bool active =
        (r.page < 0 || r.page == page) && maximum > .5 && view.IsLoaded();
    Point size{float(view.ActualWidth()), float(view.ActualHeight())};
    auto offset = horizontal ? view.HorizontalOffset() : view.VerticalOffset();
    if (underlap(r, active)) {
      reset(r);
      return;
    }
    if (!active || size.x < 1 || size.y < 1) {
      reset(r);
      return;
    }
    auto point = view.TransformToVisual(host).TransformPoint({0, 0});
    Point origin{point.X, point.Y};
    if (size != r.size || origin != r.origin) {
      reset(r);
      r.size = size;
      r.origin = origin;
    }
    float proofStart = size.y, proofEnd = size.y;
    if (r.paper) {
      proofStart = r.paper.TransformToVisual(view).TransformPoint({0, 0}).Y;
      proofEnd = proofStart + float(r.paper.ActualHeight());
    }
    for (unsigned side = 0; side < (r.startOnly ? 1u : 2u); ++side) {
      auto &s = r.strips[side];
      float remaining = float(side ? maximum - offset : offset);
      if (r.paper) {
        float distance = side
                             ? (proofStart >= size.y ? band : size.y - proofEnd)
                             : (proofEnd <= 0 ? band : proofStart);
        remaining = std::min(remaining, distance - (side ? r.below : r.above));
      }
      float t = std::clamp(remaining / band, 0.f, 1.f);
      float strength = t * t * (3 - 2 * t);
      if (!s.visual && strength > 0) {
        if (!disabled && supported && fast) {
          try {
            build(r, side, true);
          } catch (...) {
            error = winrt::to_hresult();
            supported = false;
          }
        }
        if (!s.visual)
          build(r, side, false);
      }
      if (s.visual && s.strength != strength) {
        s.visual.IsVisible(strength > 0);
        float under = side ? r.below : r.above;
        float minimum = under / (band + under * .5f);
        float len = s.fraction * (minimum + (1 - minimum) * strength);
        for (auto const &m : s.masks) {
          if (strength <= 0)
            break;
          float a = side ? 1 - len : len;
          float b = side ? 1.f : 0.f;
          m.StartPoint(horizontal ? Point{a, 0} : Point{0, a});
          m.EndPoint(horizontal ? Point{b, 0} : Point{0, b});
        }
        s.strength = strength;
      }
    }
    const float limit = (horizontal ? size.x : size.y) / 3;
    float a = r.strips[0].strength > 0 ? std::min(limit, band + r.above * .5f)
                                       : r.above;
    float b = r.strips[1].strength > 0 ? std::min(limit, band + r.below * .5f)
                                       : r.below;
    if (!a && !b && !r.clip)
      return;
    if (!r.clip) {
      auto visual = Preview::GetElementVisual(view);
      r.original = visual.Clip();
      r.clip = compositor.CreateInsetClip();
      visual.Clip(r.clip);
    }
    if (a != r.start || b != r.end) {
      if (horizontal) {
        r.clip.LeftInset(a);
        r.clip.RightInset(b);
      } else {
        r.clip.TopInset(a);
        r.clip.BottomInset(b);
      }
      r.start = a;
      r.end = b;
    }
  }
  void refresh() noexcept {
    if (suspended || !host || !host.IsLoaded())
      return;
    try {
      configure();
      for (auto &r : regions)
        if (!disabled || r.title())
          update(r);
    } catch (...) {
      error = winrt::to_hresult();
      supported = false;
      try {
        clear();
      } catch (...) {
      }
    }
  }
};
} // namespace yy::edges
