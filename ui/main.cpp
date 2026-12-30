// SPDX-License-Identifier: GPL-3.0-only
#include <limits>
#include "controller.hpp"
#include "accent.hpp"
#ifndef YY_MACTYPE_X64
#include "inject_win.hpp"
#endif
#include "loader.hpp"
#include "preview.hpp"
#include "processes.hpp"
#include "renderer.hpp"
#include "service_state.hpp"
#include "text_surface.hpp"
#include "tuning.hpp"
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>
#undef GetCurrentTime
#include <microsoft.ui.xaml.window.h>
#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.XamlTypeInfo.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Xaml.Interop.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include "window_chrome.hpp"
#include "tray_menu.hpp"
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.System.h>
#include "quick_adjust.hpp"
#include "progressive_blur.hpp"
#ifdef YEYETYPE_ACRYLIC_PROBE
#include "../tests/acrylic_probe.hpp"
#endif
using namespace yy;
using namespace winrt;
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Controls::Primitives;
namespace fs = std::filesystem;
fs::path executable() {
  wchar_t p[32768]{};
  GetModuleFileNameW(nullptr, p, 32768);
  return p;
}
S str(hstring const &text) { return S(text.c_str()); }
bool selfTest = false, visualTest = false, windowTest = false;
UINT showManagerMessage = 0;
int outcome = 0;
void failure() {
  auto msg = to_message();
  outcome = 1;
  if (selfTest)
    std::ofstream(fs::current_path() / L"selftest.log", std::ios::app)
        << to_string(msg) << std::endl;
  else
    MessageBoxW(nullptr, tr(L"启动失败"), L"YeyeType", MB_ICONERROR);
}
struct App : ApplicationT<App, Markup::IXamlMetadataProvider> {
  XamlTypeInfo::XamlControlsXamlMetaDataProvider provider;
  auto GetXamlType(winrt::Windows::UI::Xaml::Interop::TypeName const &name) {
    return provider.GetXamlType(name);
  }
  auto GetXamlType(hstring const &name) { return provider.GetXamlType(name); }
  auto GetXmlnsDefinitions() { return provider.GetXmlnsDefinitions(); }
  static void trace(std::string const &line) {
    if (selfTest)
      std::ofstream(fs::current_path() / L"selftest.log", std::ios::app)
          << line << std::endl;
  }
  App() {
    trace("Application");
    UnhandledException(
        [](auto const &,
           Microsoft::UI::Xaml::UnhandledExceptionEventArgs const &e) {
          trace("Unhandled: " + to_string(e.Message()));
        });
  }
  Window win{nullptr};
  yy::chrome::WindowChrome chrome;
  yy::edges::ProgressiveBlurEdge edges;
  FrameworkElement root{nullptr};
  S xamlSource;
  HWND hwnd{};
  fs::path home =
      selfTest ? fs::current_path() / (windowTest ? L"window-check" : L"check")
               : folder();
  StartupCheck startup{selfTest ? fs::path{} : home};
  Controller state{executable().parent_path() / L"profiles", home,
                   startup.interrupted};
#ifdef YY_MACTYPE_X64
  fs::path macDir;
  void connectMac() {
    if (state.dirty() || editingName) return;
    if (selfTest) {
      if (!visualTest || !fs::is_regular_file(home / L"fixture/MacType.ini")) return;
      macDir=home / L"fixture";
    } else macDir = mac::locate();
    if (!macDir.empty()) {
      try {
        state.connect(macDir);
      } catch (const std::exception &) {
        // Never repair or seed an existing MacType installation.
        if (!state.backend.install.empty())
          state = Controller(executable().parent_path() / L"profiles", home);
      }
    } else if (!state.backend.install.empty())
      state = Controller(executable().parent_path() / L"profiles", home);
  }
  void macWizard() {
    if (selfTest) return;
    auto wizard = macDir / L"MacWiz.exe";
    auto target = macDir.empty()
        ? L"https://github.com/snowie2000/mactype/releases/tag/v1.2025.6.9"
        : wizard.c_str();
    if ((INT_PTR)ShellExecuteW(hwnd, L"open", target, nullptr,
                             macDir.empty() ? nullptr : macDir.c_str(), SW_SHOW) <= 32)
      throw std::runtime_error("Cannot open MacType");
  }
#endif
  bool syncing = false, exiting = false, tray = false;
  NOTIFYICONDATAW icon{sizeof(icon)};
  HICON appIcon(int side) const {
    return (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
                             IMAGE_ICON, side, side, LR_SHARED);
  }
  void updateTray() {
    auto title =
        S(L"YeyeType · ") +
#ifdef YY_MACTYPE_X64
        L"MacType" +
#else
        (state.flag(L"Enabled", true) ? tr(L"已启用") : tr(L"已关闭")) +
#endif
        L" · " + state.path().stem().wstring();
    wcsncpy_s(icon.szTip, title.c_str(), _TRUNCATE);
    if (tray)
      Shell_NotifyIconW(NIM_MODIFY, &icon);
  }
  int api = int(Backend::Gdi);
  Backend previewBackend() const { return Backend(api); }
  double viewScale = 0;
  std::vector<S> fonts;
  // All four pages live for the lifetime of this static XAML tree. Bind the
  // control once while it is in the namescope. A collapsed page can become
  // undiscoverable via FindName after the first composition pass.
  std::map<S, Windows::Foundation::IInspectable> controls;
  template <class T> T get(const wchar_t *name) {
    auto it = controls.find(name);
    if (it == controls.end()) {
      auto value = root.FindName(name);
      if (!value)
        throw std::runtime_error("Missing XAML control: " +
                                 to_string(hstring(name)));
      it = controls.emplace(name, std::move(value)).first;
    }
    return it->second.as<T>();
  }
  void note(S value) {
    auto note = get<TextBlock>(L"Message");
    note.Text(value);
    note.Visibility(value.empty() ? Visibility::Collapsed
                                  : Visibility::Visible);
  }
  template <class F> void run(F f, bool clearNote = true) {
    if (syncing)
      return;
    try {
      if (clearNote) note(L"");
      f();
    } catch (...) {
      syncing = false;
      if (selfTest)
        failure();
      auto why = to_message();
#ifdef YY_MACTYPE_X64
      try { throw; }
      catch (const std::system_error &e) {
        if (e.code().value() == ERROR_ACCESS_DENIED) {
          note(tr(L"配置只读"));
          return;
        }
      } catch (...) {}
#endif
      note(tr(L"操作失败"));
      std::ofstream(state.dir / L"events.log", std::ios::app)
          << to_string(why) << "\n";
    }
  }
  template <class F> void button(const wchar_t *name, F f) {
    get<Button>(name).Click([this, f](auto &&, auto &&) { run(f); });
  }

  // Keep samples at 1:1 device pixels. Both comparison panels use the same
  // horizontal scroll viewport, so baseline and origin stay aligned.
  void setSample(const wchar_t *name, const yy::Image &image,
                 yy::preview::Extent size, double scale) {
    const int w = size.width;
    auto control = get<Controls::Image>(name);
    Media::Imaging::WriteableBitmap bitmap(w, size.height);
    auto buffer = bitmap.PixelBuffer();
    auto data = buffer.data();
    for (int y = 0; y < size.height; ++y)
      memcpy(data + size_t(y) * w * 4,
             image.pixels.data() + size_t(y) * image.width, size_t(w) * 4);
    bitmap.Invalidate();
    control.Width(w / scale);
    control.Height(size.height / scale);
    control.Source(bitmap);
    control.Visibility(Visibility::Visible);
  }
  void loadFonts() {
    if (!fonts.empty())
      return;
    auto names = yy::fontFamilies();
    auto select = get<ComboBox>(L"SampleFont");
    for (const auto &name : names)
      select.Items().Append(box_value(hstring(name)));
    fonts = std::move(names);
  }
  unsigned previewGlyphs{};
  void preview() {
    if (inTray) {
      previewOnShow = true;
      return;
    }
    bool tuning = get<Grid>(L"Tuner").Visibility() == Visibility::Visible;
    if (!tuning &&
        get<ScrollViewer>(L"Wizard").Visibility() != Visibility::Visible)
      return;
    const auto backend = previewBackend();
    const auto &profile = tuning ? state.draft : state.active;
    if (tuning) {
      loadFonts();
      for (auto name : {L"Gamma", L"Contrast", L"Weight"}) {
        wchar_t value[32];
        swprintf_s(value, L"%.2f", get<Slider>(name).Value());
        get<TextBlock>((S(name) + L"Value").c_str()).Text(value);
      }
      auto title = get<TextBlock>(L"Editing");
      auto name = state.path().stem().wstring();
      if (str(title.Text()) != name) {
        title.Text(name);
        get<ScrollViewer>(L"TitleScroll").ChangeView(0., nullptr, nullptr, true);
        titlePan.backwards = false;
        pauseTitle();
      }
      updateHeading();
      updateRestoreLinks();

      auto level = std::lround(get<Slider>(L"Level").Value());
      get<TextBlock>(L"LevelValue")
          .Text(get<Slider>(L"Level").IsEnabled()
                    ? std::to_wstring(level) + L"%"
                    : tr(L"关"));
    }
    int index = get<ComboBox>(L"SampleSize").SelectedIndex();
    int size = tuning && index >= 0 ? yy::preview::sizes.at(size_t(index)) : 20;
    const double scale =
        viewScale > 0 ? viewScale : GetDpiForWindow(hwnd) / 96.;
    const int px = std::clamp(int(std::lround(size * scale)), 6, 256);
    const int fi = get<ComboBox>(L"SampleFont").SelectedIndex();
    auto family = tuning && fi > 0 ? fonts.at(size_t(fi - 1)) : S{};
    const auto samples = yy::preview::samples(
        family, tuning ? str(get<TextBox>(L"SampleText").Text()) : S{});
    const bool enabled = tuning || state.flag(L"Enabled", true);
    const auto variant =
        tuning ? get<ComboBox>(L"SampleStyle").SelectedIndex() : 0;
    yy::TextStyle style{bool(variant & 1), bool(variant & 2)};
    if (tuning) {
      if (get<CheckBox>(L"DarkPaper").IsChecked().Value()) {
        style.background = 0x202020;
        style.foreground = 0xf5f5f5;
      }
      for (auto id : {L"BeforePaper", L"AfterPaper"})
        get<Border>(id).Background(
            Media::SolidColorBrush(colorOf(style.background)));
    }
    previewGlyphs = 0;
    for (size_t i = 0; i < samples.size(); i++) {
      const auto &sample = samples[i];
      auto draw = [&](bool active) {
        return yy::render(profile, backend, sample.family, sample.text, px,
                          active, yy::preview::width(sample, px), style);
      };
      auto image = draw(enabled);
      previewGlyphs += image.stats.freeTypeGlyphs;
      yy::preview::Extent sizePixels(px);
      sizePixels.include(image, style.background);
      if (tuning) {
        auto original = draw(false);
        sizePixels.include(original, style.background);
        setSample(i ? L"BeforeHan" : L"BeforeLatin", original, sizePixels,
                  scale);
        setSample(i ? L"AfterHan" : L"AfterLatin", image, sizePixels, scale);
      } else
        setSample(i ? L"Han" : L"Latin", image, sizePixels, scale);
    }
    if (!tuning) {
      int smallPx = int(std::round(13 * scale));
      auto sample =
          yy::render(profile, backend, L"Segoe UI",
                     L"Windows 11    0123456789    Aa Bb Cc    文件夹    设置",
                     smallPx, enabled, smallPx * 42);
      yy::preview::Extent measured(smallPx);
      measured.include(sample);
      setSample(L"Small", sample, measured, scale);
    }
    if (tuning && samples.size() == 1) {
      for (auto name : {L"BeforeHan", L"AfterHan"})
        get<Controls::Image>(name).Visibility(Visibility::Collapsed);
    }
  }
  S section() {
    return yy::preview::freeType(previewBackend()) ? L"General"
                                                   : L"DirectWrite";
  }
  S selectedFamily() {
    auto i = get<ComboBox>(L"SampleFont").SelectedIndex();
    return i > 0 && size_t(i) <= fonts.size() ? fonts[size_t(i) - 1] : S{};
  }
  S overrideFamily() {
    if (!yy::preview::freeType(previewBackend()))
      return {};
    auto name = selectedFamily();
    if (name.empty() || state.draft.get(L"Individual", name).empty())
      return {};
    return name;
  }
  void visible(const wchar_t *name, bool on) {
    get<FrameworkElement>(name).Visibility(on ? Visibility::Visible
                                              : Visibility::Collapsed);
  }
  static Windows::UI::Color colorOf(unsigned rgb) {
    return {255, BYTE(rgb >> 16), BYTE(rgb >> 8), BYTE(rgb)};
  }
  static unsigned rgbOf(Windows::UI::Color c) {
    return (unsigned(c.R) << 16) | (unsigned(c.G) << 8) | c.B;
  }
  void swatch(const wchar_t *name, unsigned rgb) {
    auto b = get<Button>(name);
    auto c = colorOf(rgb);
    b.Background(Media::SolidColorBrush(c));
    b.Foreground(Media::SolidColorBrush(
        colorOf((299 * c.R + 587 * c.G + 114 * c.B) > 140000 ? 0 : 0xffffff)));
  }
  void chooseColor(bool second) {
    auto value =
        yy::font::ShadowPair::parse(state.draft.get(L"General", L"Shadow"));
    if (!value)
      return;
    ColorPicker picker;
    picker.IsAlphaEnabled(false);
    picker.IsMoreButtonVisible(root.ActualHeight() < 570);
    picker.Width(std::clamp(
        get<ScrollViewer>(L"Parameters").ActualWidth() - 44., 210., 294.));
    picker.Color(colorOf(second ? value->secondColor : value->color));
    picker.ColorChanged([this, second, first = true](auto &&,
                                                     auto args) mutable {
      run([&] {
        auto next =
            yy::font::ShadowPair::parse(state.draft.get(L"General", L"Shadow"));
        if (!next)
          return;
        auto &rgb = second ? next->secondColor : next->color;
        if (rgb == rgbOf(args.NewColor()))
          return;
        rgb = rgbOf(args.NewColor());
        (second ? shadowDraft.secondColor : shadowDraft.color) = rgb;
        auto p = state.draft;
        p.set(L"General", L"Shadow", next->serialize());
        if (first)
          state.edit(std::move(p));
        else
          state.draft = std::move(p);
        first = false;
        swatch(second ? L"SecondShade" : L"Shade", rgb);
        SetTimer(hwnd, 87, 90, nullptr);
      });
    });
    Flyout flyout;
    flyout.Content(picker);
    // The default anchor falls to the right of the button in a short
    // window and covers the very pixels being adjusted.
    FlyoutShowOptions placement;
    placement.Position(Windows::Foundation::Point{20, 4});
    placement.Placement(FlyoutPlacementMode::BottomEdgeAlignedLeft);
    flyout.ShowAt(root, placement);
  }
  yy::font::ShadowPair shadowDraft{};
  fs::path shadowSource;
  void syncOptions() {
    const auto &p = state.draft;
    const bool ft = yy::preview::freeType(previewBackend());
    const auto family = overrideFamily();
    const auto opt = yy::font::Options::read(
        p, family.empty() ? S{} : p.get(L"Individual", family));
    auto number = [&](const wchar_t *key, int fallback = 0) {
      return p.number(L"General", key, fallback);
    };
    visible(L"SpecificRow", ft);
    visible(L"SubPanel", ft);
    get<CheckBox>(L"Specific").IsEnabled(!selectedFamily().empty());
    get<CheckBox>(L"Specific").IsChecked(!family.empty());
    for (auto name :
         {L"ShapePanel", L"Shading", L"Boundary", L"Extras", L"WeightLabel", L"WeightValue", L"WeightSteps"})
      visible(name, ft);
    visible(L"LevelLabel", !ft);
    visible(L"LevelValue", !ft);
    visible(L"LevelSteps", !ft);
    visible(L"AARow", ft);
    visible(L"HintingRow", ft);
    visible(L"NativePanel", !ft);
    bool nativeEnabled = number(L"DirectWrite", 1) != 0;
    get<CheckBox>(L"NativeEnabled").IsChecked(nativeEnabled);
    for (auto id : {L"RenderingMode", L"GridFit", L"PixelOrder"}) {
      visible((S(id)+L"Row").c_str(), !ft);
      get<ComboBox>(id).IsEnabled(nativeEnabled);
    }
    get<ComboBox>(L"PixelOrder")
        .SelectedIndex(opt.aa == 2 || opt.aa == 4   ? 1
                       : opt.aa == 3 || opt.aa == 5 ? 2
                                                    : 0);
    get<ComboBox>(L"GridFit").SelectedIndex(std::min(2, opt.hint));
    get<ComboBox>(L"RenderingMode")
        .SelectedIndex(int(
            std::clamp(p.number(L"DirectWrite", L"RenderingMode", 5), 0., 6.)));
    get<ComboBox>(L"Hinting").SelectedIndex(opt.hint);
    get<ComboBox>(L"AA").SelectedIndex(opt.aa == -1 ? 7 : opt.aa);
    get<NumberBox>(L"NormalWeight").Value(opt.normal);
    get<NumberBox>(L"BoldWeight").Value(opt.bold);
    get<NumberBox>(L"ItalicSlant").Value(opt.italic);
    get<ComboBox>(L"BolderMode")
        .SelectedIndex(int(std::clamp(number(L"BolderMode"), 0., 2.)));
    for (auto id : {L"TextTuning", L"TextTuningR", L"TextTuningG",
                    L"TextTuningB", L"MaxHeight"}) {
      auto box = get<NumberBox>(id);
      box.Value(std::clamp(number(id), box.Minimum(), box.Maximum()));
    }
    visible(L"TextTuningRow", opt.aa == 0 || opt.aa == 1);
    visible(L"LcdPanel", opt.aa >= 2);
    visible(L"LcdFilterRow", opt.aa != 6);
    auto filter = tuning::filter(p);
    get<ComboBox>(L"LcdFilter").SelectedIndex(filter);
    visible(L"WeightsRow", opt.aa != 6 && filter == 3);
    get<TextBox>(L"Weights").Text(p.get(L"General", L"LcdFilterWeight"));
    auto gammaMode = int(std::clamp(number(L"GammaMode"), -1., 2.));
    get<ComboBox>(L"GammaMode").SelectedIndex(gammaMode + 1);
    int mode = get<ComboBox>(L"RenderingMode").SelectedIndex();
    bool contours = previewBackend() == Backend::Direct2D && mode == 6;
    bool raster = nativeEnabled && mode != 1 && !contours;
    get<Slider>(L"Gamma").IsEnabled(ft ? gammaMode == 0 : raster);
    get<Slider>(L"Contrast").IsEnabled(ft || raster);
    get<Slider>(L"Level").IsEnabled(raster && opt.aa >= 2 && opt.aa <= 5);
    get<ComboBox>(L"PixelOrder").IsEnabled(raster);
    get<ComboBox>(L"GridFit").IsEnabled(nativeEnabled && !contours);
    get<CheckBox>(L"HintSmallFont").IsChecked(number(L"HintSmallFont") != 0);
    get<CheckBox>(L"Kerning").IsChecked(opt.kerning != 0);
    auto pair = yy::font::ShadowPair::parse(p.get(L"General", L"Shadow"));
    if (shadowSource != state.path()) {
      shadowSource = state.path();
      shadowDraft = {};
    }
    if (pair) {
      if (!pair->dual) {
        pair->secondOpacity = shadowDraft.secondOpacity;
        pair->secondColor = shadowDraft.secondColor;
      }
      shadowDraft = *pair;
    }
    const auto &shadow = shadowDraft;
    get<CheckBox>(L"Shadow").IsChecked(pair.has_value());
    get<CheckBox>(L"DualShadow").IsChecked(shadow.dual);
    visible(L"ShadowPanel", pair.has_value());
    visible(L"SecondShadow", shadow.dual);
    get<NumberBox>(L"OffsetX").Value(shadow.x);
    get<NumberBox>(L"OffsetY").Value(shadow.y);
    get<NumberBox>(L"Opacity").Value(shadow.opacity);
    get<NumberBox>(L"SecondOpacity").Value(shadow.secondOpacity);
    swatch(L"Shade", shadow.color);
    swatch(L"SecondShade", shadow.secondColor);
    get<Button>(L"Shade").Content(
        box_value(hstring(tr(shadow.dual ? L"选择主色" : L"选择颜色"))));
  }
  void updateOptions() {
    syncing = true;
    syncOptions();
    syncing = false;
    SetTimer(hwnd, 87, 90, nullptr);
  }
  void changeStyle(size_t index, int value) {
    auto p = state.draft;
    tuning::setStyle(p, overrideFamily(), index, value);
    state.edit(std::move(p));
    updateOptions();
  }
  S profileLabel(const S &name) const {
#ifdef YY_MACTYPE_X64
    if (!state.backend.external.empty() && name==state.backend.externalName)
      return state.backend.external.filename().wstring()+L" · "+tr(L"自定义");
#endif
    return name;
  }
  S editingMapping;
  tuning::MappingStatus validateMapping() {
    auto status = tuning::checkMapping(state.draft, editingMapping,
        str(get<TextBox>(L"From").Text()), str(get<TextBox>(L"To").Text()));
    auto label = get<TextBlock>(L"MappingError");
    auto error = status == tuning::MappingStatus::duplicate ? tr(L"原字体已存在")
               : status == tuning::MappingStatus::invalid ? tr(L"字体名称无效") : L"";
    label.Text(error);
    label.Visibility(*error ? Visibility::Visible : Visibility::Collapsed);
    get<Button>(L"ApplyMapping").IsEnabled(status == tuning::MappingStatus::valid);
    return status;
  }
  void openMapping(Button anchor, S from) {
    editingMapping = from;
    auto tip = get<TeachingTip>(L"MappingTip");
    tip.Target(anchor);
    tip.Title(from.empty() ? tr(L"添加规则") : tr(L"编辑规则"));
    get<TextBox>(L"From").Text(from);
    get<TextBox>(L"To").Text(state.draft.get(tuning::substitutions, from));
    validateMapping();
    tip.IsOpen(true);
  }
  void commitMappings(Ini next) {
    state.edit(std::move(next));
    refreshMappings();
    preview();
  }
  void refreshMappings() {
    auto rows = get<StackPanel>(L"MappingRows").Children();
    rows.Clear();
    if (!state.draft.number(L"General", tuning::substitutions, 0)) return;
    auto layout = root.Resources().Lookup(box_value(L"MappingRow")).as<DataTemplate>();
    for (auto const &[source, target] : tuning::mappings(state.draft)) {
      const S from = source;
      auto row = layout.LoadContent().as<Grid>();
      row.FindName(L"SourceFamily").as<TextBlock>().Text(from);
      row.FindName(L"TargetFamily").as<TextBlock>().Text(target);
      auto action = [&](const wchar_t *id, const wchar_t *label) {
        auto control = row.FindName(id).as<Button>();
        Automation::AutomationProperties::SetName(control, S(tr(label)) + L" · " + from);
        ToolTipService::SetToolTip(control, box_value(hstring(tr(label))));
        return control;
      };
      action(L"EditMapping", L"编辑规则").Click([this, from](auto const &sender, auto &&) {
        run([&] { openMapping(sender.template as<Button>(), from); });
      });
      action(L"DeleteMapping", L"移除规则").Click([this, from](auto &&, auto &&) {
        run([&] {
          auto next = state.draft;
          next.eraseField(tuning::substitutions, from);
          commitMappings(std::move(next));
        });
      });
      rows.Append(row);
    }
  }
  void bindMappings() {
    button(L"AddMapping", [this] { openMapping(get<Button>(L"AddMapping"), {}); });
    button(L"CancelMapping", [this] { get<TeachingTip>(L"MappingTip").IsOpen(false); });
    get<TextBox>(L"From").Loaded([](auto const &sender, auto &&) {
      auto field = sender.template as<TextBox>();
      field.Focus(FocusState::Programmatic);
      field.SelectAll();
    });
    for (auto id : {L"From", L"To"})
      get<TextBox>(id).TextChanged([this](auto &&, auto &&) {
        if (!syncing) validateMapping();
      });
    button(L"ApplyMapping", [this] {
      if (validateMapping() != tuning::MappingStatus::valid) return;
      auto next = state.draft;
      tuning::putMapping(next, editingMapping, str(get<TextBox>(L"From").Text()),
                         str(get<TextBox>(L"To").Text()));
      get<TeachingTip>(L"MappingTip").IsOpen(false);
      commitMappings(std::move(next));
    });
  }
  void sync() {
    if (inTray) {
      updateTray();
      syncOnShow = true;
      return;
    }
    restoreBase.reset();
    syncing = true;
#ifdef YY_MACTYPE_X64
    visible(L"MacRow", true);
    visible(L"EnabledRow", false);
    visible(L"LoadModeRow", false);
    visible(L"WhiteRow", false);
    get<TextBlock>(L"PlatformInfo").Text(L"x64  ·  GPLv3  ·  MacType");
    get<TextBlock>(L"MacStatus").Text(tr(macDir.empty() ? L"未连接" :
        state.backend.install.empty() ? L"配置不可用" :
        state.backend.linked() ? L"配置已链接" : L"直接读取"));
    get<Button>(L"MacAction").Content(box_value(hstring(tr(macDir.empty() ? L"下载 MacType" : L"打开向导"))));
#endif
    auto &p = state.draft;
    auto sec = section();
    auto enabled = state.flag(L"Enabled", true);
    get<CheckBox>(L"Enabled").IsChecked(enabled);
    if (tray)
      updateTray();
    get<Button>(L"Restart").IsEnabled(enabled);
    get<ComboBox>(L"Mode").SelectedIndex(int(
        std::clamp(state.global.number(L"YeyeType", L"Manual", 0), 0., 2.)));
    auto profiles = get<ComboBox>(L"Profile");
    profiles.Items().Clear();
    const auto currentProfile = key(state.profileName());
    for (auto &name : state.choices) {
      profiles.Items().Append(box_value(hstring(profileLabel(name))));
      if (currentProfile == key(name))
        profiles.SelectedIndex(profiles.Items().Size() - 1);
    }
    get<ComboBox>(L"Api").SelectedIndex(api);
    auto engines = get<SelectorBar>(L"Engine");
    engines.SelectedItem(engines.Items().GetAt(api));
    syncOptions();
    bool native = sec == L"DirectWrite";
    auto gamma = get<Slider>(L"Gamma");
    gamma.Minimum(.1);
    gamma.Maximum(5.);
    gamma.Value(native ? directWriteGamma(p)
                       : p.number(sec, L"GammaValue", 1.5));
    get<Slider>(L"Contrast").Maximum(native ? 10. : 5.);
    get<Slider>(L"Contrast").Value(p.number(sec, L"Contrast", 1));
    get<Slider>(L"Weight").Value(p.number(L"General", L"RenderWeight", 1.));
    get<Slider>(L"Level").Value(
        100 *
        std::clamp(p.number(L"DirectWrite", L"ClearTypeLevel", 1), 0., 1.));

    get<StackPanel>(L"FontMapping")
        .Visibility(yy::preview::freeType(previewBackend()) &&
                            p.number(L"General", L"FontSubstitutes", 0)
                        ? Visibility::Visible
                        : Visibility::Collapsed);
    get<CheckBox>(L"Sub").IsChecked(
        bool(p.number(L"General", L"FontSubstitutes", 0)));
    refreshMappings();
    get<CheckBox>(L"Startup").IsChecked(state.flag(L"Startup"));
    get<CheckBox>(L"Hide").IsChecked(state.flag(L"Hide", true));
    get<CheckBox>(L"White").IsChecked(state.flag(L"AllowOnly"));
    int theme =
        (int)std::clamp(state.global.number(L"YeyeType", L"Theme", 0), 0., 2.);
    root.RequestedTheme((ElementTheme)theme);
    get<ComboBox>(L"Theme").SelectedIndex(theme);
    get<ComboBox>(L"AccentMode").SelectedIndex(accent::Choice::read(state.global).mode);
    get<ComboBox>(L"Language").SelectedIndex(int(yy::locale::active));
    syncing = false;
    if (get<Grid>(L"Processes").Visibility() == Visibility::Visible)
      processes(false);
    preview();
  }
  bool discard() {
    bool renamed = editingName && str(get<TextBox>(L"SaveName").Text()) !=
                                      state.path().stem().wstring();
    return (!state.dirty() && !renamed) ||
           MessageBoxW(hwnd, tr(L"放弃尚未保存的调整？"), L"YeyeType",
                       MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES;
  }
  void choose(size_t i) {
    if (i < state.choices.size() && discard()) {
      try {
        state.select(state.choices[i]);
        if (editingName) editName(false);
      } catch (const std::runtime_error &) {
        sync();
        note(tr(L"方案加载失败"));
        return;
      }
    }
    sync();
  }
  void supervise() {
#ifndef YY_MACTYPE_X64
    if (!selfTest)
      inject::spawn(L"--loop"); // the loader is single-instance
#endif
  }
  void stopSupervisor() {
#ifndef YY_MACTYPE_X64
    if (!selfTest)
      inject::spawn(L"--stop", 3000);
#endif
  }
  void restart() {
    state.setting(L"Generation",
                  (int)state.global.number(L"YeyeType", L"Generation", 0) + 1);
    supervise(); // attach processes started since the last sweep
    sync();
    note(tr(L"已请求重载"));
  }
  void toggle() {
    bool on = !state.flag(L"Enabled", true);
    state.setting(L"Enabled", on);
    if (on)
      supervise();
    else
      stopSupervisor();
    sync();
  }
  yy::processes::Snapshot running;
  std::vector<yy::processes::Row> processRows;
  Rule selectedRule() {
    int i = get<ComboBox>(L"RuleKind").SelectedIndex();
    return yy::processes::kinds.at(i < 0 ? 0 : size_t(i));
  }
  void updateRule() {
    auto kind = selectedRule();
    bool local = get<ComboBox>(L"Scope").SelectedIndex() == 1;
    auto name = key(str(get<TextBox>(L"Exe").Text()));
    auto layer = local ? 2u : 1u;
    auto src = state.policy().entries(kind).hit(name);
    bool valid = name.size() > 4 && name.ends_with(L".exe") &&
                 name.find_first_of(L"[];=\\/\r\n\t:*?\"<>|") == S::npos;
    get<Button>(L"Exclude").IsEnabled(valid && !(src & layer));
    get<Button>(L"Remove").IsEnabled(valid && (src & layer));
    S label;
    if (!name.empty() && !valid)
      label = tr(L"文件名无效");
    else if (kind == Rule::Include && !state.flag(L"AllowOnly"))
      label = tr(L"白名单已关闭");
    else if (src)
      label = yy::processes::source(src);
    get<TextBlock>(L"RuleNote").Text(label);
  }
  void applyRule(S const &name, bool local, bool add, Rule kind) {
    if (local && state.dirty()) {
      note(tr(L"方案未保存"));
      return;
    }
    state.rule(name, local, add, kind);
    processes(false);
  }
  MenuFlyout exclusionMenu(S const &name, unsigned excluded) {
    MenuFlyout menu;
    for (bool local : {false, true}) {
      MenuFlyoutItem command;
      command.Text(tr(local ? L"仅在当前方案排除" : L"全局排除进程"));
      command.IsEnabled(!(excluded & (local ? 2u : 1u)));
      command.Click([this, name, local](auto &&, auto &&) {
        run([&] {
          get<TextBox>(L"Exe").Text(name);
          get<ComboBox>(L"Scope").SelectedIndex(local ? 1 : 0);
          get<ComboBox>(L"RuleKind").SelectedIndex(int(Rule::Unload));
          applyRule(name, local, true, Rule::Unload);
        });
      });
      menu.Items().Append(command);
    }
    return menu;
  }
  void processes(bool refresh = true) {
    if (inTray) return;
    if (refresh) {
      if (selfTest)
        running = {{L"example.exe", L""},
                   {L"system-example.exe", tr(L"系统保护")}};
      else
        running = yy::processes::snapshot();
    }
    auto list = get<ListView>(L"List");
    list.Items().Clear();
    const auto policy = state.policy();
    processRows = yy::processes::rows(
        running, policy, get<ComboBox>(L"Filter").SelectedIndex(),
        str(get<TextBox>(L"Search").Text()),
        selfTest ? yy::processes::Live{} : yy::processes::liveHooks());
    for (auto &entry : processRows) {
      ListViewItem item;
      item.HorizontalContentAlignment(HorizontalAlignment::Stretch);
      Grid grid;
      auto rowStyle = list.Items().Size() ? L"FormRow" : L"FormStart";
      grid.Style(root.Resources().Lookup(box_value(hstring(rowStyle))).as<Style>());
      grid.MinHeight(34);
      grid.Padding({10, 4, 12, 4});
      item.IsHoldingEnabled(true);
      auto menu = exclusionMenu(entry.name, policy.entries(Rule::Unload).hit(entry.name));
      menu.Opening([target = make_weak(item)](auto &&, auto &&) {
        if (auto row = target.get())
          row.IsSelected(true);
      });
      item.ContextFlyout(menu);
      ColumnDefinition left, right;
      left.Width({4, GridUnitType::Star});
      right.Width({3.6, GridUnitType::Star});
      grid.ColumnDefinitions().Append(left);
      grid.ColumnDefinitions().Append(right);
      ColumnDefinition origin;
      origin.Width({2.4, GridUnitType::Star});
      grid.ColumnDefinitions().Append(origin);
      grid.ColumnSpacing(12);
      TextBlock name, status;
      name.Text(entry.name);
      name.TextTrimming(TextTrimming::CharacterEllipsis);
      ToolTipService::SetToolTip(name, box_value(hstring(entry.name)));
      name.VerticalAlignment(VerticalAlignment::Center);
      status.Text(entry.status);
      status.TextWrapping(TextWrapping::Wrap);
      grid.Children().Append(name);
      Grid::SetColumn(status, 1);
      status.VerticalAlignment(VerticalAlignment::Center);
      grid.Children().Append(status);
      if (!entry.sources.empty()) {
        TextBlock layers;
        layers.Text(entry.sources);
        Grid::SetColumn(layers, 2);
        layers.VerticalAlignment(VerticalAlignment::Center);
        layers.Opacity(.78);
        layers.TextWrapping(TextWrapping::Wrap);
        grid.Children().Append(layers);
      }
      item.Content(grid);
      list.Items().Append(item);
    }
    get<TextBlock>(L"EmptyList")
        .Visibility(processRows.empty() ? Visibility::Visible
                                        : Visibility::Collapsed);
    updateRule();
    note(L"");
  }
  static constexpr UINT_PTR idleTimer = 90;
  static constexpr UINT idleDelay = 60000;
  bool inTray{}, reclaimed{}, syncOnShow{}, previewOnShow{};
  ULONGLONG reclaimAt{};

  void hideToTray() {
    if (inTray) return;
    inTray = edges.suspended = true;
    KillTimer(hwnd, titleTimer);
    ShowWindow(hwnd, SW_HIDE);
    reclaimAt = GetTickCount64() + idleDelay;
    SetTimer(hwnd, idleTimer, idleDelay, nullptr);
  }
  void reclaimView() {
    if (!inTray || reclaimed || IsWindowVisible(hwnd)) return;
    if (!trayMenu.isOpen()) releaseMenu();
    reclaimed = true;
    edges.releaseSurfaces();
    for (auto id : {L"Latin", L"Han", L"Small", L"BeforeLatin", L"BeforeHan",
                    L"AfterLatin", L"AfterHan"}) {
      auto it = controls.find(id);
      if (it != controls.end()) it->second.as<Controls::Image>().Source(nullptr);
    }
    get<ListView>(L"List").Items().Clear();
    running.clear();
    std::vector<yy::processes::Row>().swap(processRows);
    restoreBase.reset();
    // One trim per long stay in the tray. Do not set a permanent memory cap.
    SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1));
  }
  void show() {
    KillTimer(hwnd, idleTimer);
    if (inTray) {
      inTray = edges.suspended = false;
      run([&] {
        if (syncOnShow) {
          sync();
          syncOnShow = false;
        } else if (reclaimed || previewOnShow) {
          preview();
        }
        reclaimed = previewOnShow = false;
        if (get<Grid>(L"Processes").Visibility() == Visibility::Visible)
          processes();
        edges.refresh();
        pauseTitle();
      }, false);
    }
    ShowWindow(hwnd, IsIconic(hwnd) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(hwnd);
  }
  void quit() {
    if (!discard())
      return;
#ifndef YY_MACTYPE_X64
    state.setting(L"Enabled", 0);
    stopSupervisor();
#endif
    exiting = true;
    releaseMenu();
    Shell_NotifyIconW(NIM_DELETE, &icon);
    win.Close();
    Exit();
  }
  yy::tray::Host trayMenu;
  static constexpr UINT_PTR menuTimer = 91;
  bool shellV4{};
  void addTray() {
    icon.uFlags |= NIF_SHOWTIP;
    tray = Shell_NotifyIconW(NIM_ADD, &icon);
    icon.uVersion = NOTIFYICON_VERSION_4;
    shellV4 = tray && Shell_NotifyIconW(NIM_SETVERSION, &icon);
  }
  void releaseMenu() {
    KillTimer(hwnd, menuTimer);
    trayMenu.release();
  }
  void menuAt(POINT pt) {
    if (trayMenu.isOpen() || exiting) return;
    try {
      std::vector<S> labels;
      int selected = -1;
      auto current = key(state.profileName());
      for (auto const &profile : state.choices) {
        if (key(profile) == current) selected = int(labels.size());
        labels.push_back(profileLabel(profile));
      }
      bool installed = false;
#ifdef YY_MACTYPE_X64
      installed = !macDir.empty();
#endif
      auto flyout = yy::tray::makeMenu(labels, selected, state.flag(L"Enabled", true),
          installed, [this](int id) {
            // Let WinUI finish Click before showing dialogs or closing windows.
            root.DispatcherQueue().TryEnqueue([this, strong = get_strong(), id] {
              if (!exiting) run([&] { handleTrayCommand(id); });
            });
          });
      trayMenu.open(pt, root.RequestedTheme(), flyout, hwnd, tray ? icon.uID : 0,
                    menuTimer, idleDelay, [this, pt] {
        trace("Tray flyout attach failed: " + to_string(to_message()));
        root.DispatcherQueue().TryEnqueue([this, strong = get_strong(), pt] {
          if (exiting) return;
          releaseMenu();
          if (!windowTest) run([&] { systemMenu(pt); });
        });
      });
      return;
    } catch (...) {
      trace("Tray flyout failed: " + to_string(to_message()));
      releaseMenu();
      if (windowTest) throw;
    }
    systemMenu(pt);
  }
  void systemMenu(POINT pt) {
    // Retain a plain system menu if a separate XAML window is unavailable.
    HMENU m = CreatePopupMenu(), p = CreatePopupMenu();
    const auto currentProfile = key(state.profileName());
    for (size_t i = 0; i < state.choices.size(); i++)
      AppendMenuW(
          p,
          MF_STRING |
              (currentProfile == key(state.choices[i]) ? MF_CHECKED : 0),
          100 + i, profileLabel(state.choices[i]).c_str());
    AppendMenuW(m, MF_POPUP, (UINT_PTR)p, tr(L"配置文件"));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
#ifdef YY_MACTYPE_X64
    AppendMenuW(m, MF_STRING, 2, tr(macDir.empty() ? L"下载 MacType" : L"打开向导"));
#else
    bool on = state.flag(L"Enabled", true);
    AppendMenuW(m, MF_STRING | (on ? MF_CHECKED : 0), 1, tr(L"启用字体渲染"));
    AppendMenuW(m, on ? MF_STRING : MF_GRAYED, 2, tr(L"重新启动渲染"));
#endif
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 3, tr(L"打开 YeyeType"));
    AppendMenuW(m, MF_STRING, 4, tr(L"完全退出"));
    SetForegroundWindow(hwnd);
    int item = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0,
                              hwnd, nullptr);
    DestroyMenu(m);
    handleTrayCommand(item);
  }
  void handleTrayCommand(int item) {
    if (item >= 100)
      choose(item - 100);
#ifdef YY_MACTYPE_X64
    if (item == 2)
      macWizard();
#else
    if (item == 1)
      toggle();
    if (item == 2)
      restart();
#endif
    if (item == 3)
      show();
    if (item == 4)
      quit();
  }
  static LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR,
                               DWORD_PTR data) {
    auto &app = *(App *)data;
#ifdef YY_MACTYPE_X64
    if (msg == WM_ACTIVATE && LOWORD(w) != WA_INACTIVE && !selfTest &&
        !app.state.dirty() && !app.editingName)
      app.run([&] { app.connectMac(); app.sync(); });
#endif
    static UINT created = RegisterWindowMessageW(L"TaskbarCreated");
    if (showManagerMessage && msg == showManagerMessage) {
      app.show();
      return 0;
    }
    if (!windowTest && created && msg == created)
      app.addTray();
    if (msg == WM_GETMINMAXINFO) {
      auto info = reinterpret_cast<MINMAXINFO *>(l);
      info->ptMinTrackSize = {MulDiv(660, GetDpiForWindow(h), 96),
                              MulDiv(450, GetDpiForWindow(h), 96)};
      return 0;
    }
    if (msg == WM_CLOSE && !app.exiting) {
      if (app.tray && app.state.flag(L"Hide", true))
        app.hideToTray();
      else
        app.run([&] { app.quit(); });
      return 0;
    }
    if (msg == WM_APP + 1) {
      const UINT action = LOWORD(l);
      if (action == NIN_KEYSELECT || action == WM_LBUTTONUP ||
          (action == NIN_SELECT && !IsWindowVisible(h)))
        app.show();
      if (action == WM_CONTEXTMENU || (!app.shellV4 && action == WM_RBUTTONUP)) {
        // WM_CONTEXTMENU does not guarantee anchor coordinates in wParam.
        // The shell rectangle works for both keyboard and pointer activation.
        POINT pt{};
        NOTIFYICONIDENTIFIER id{sizeof(id), h, app.icon.uID};
        RECT bounds{};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &bounds)))
          pt = {(bounds.left + bounds.right) / 2, bounds.top};
        else
          GetCursorPos(&pt);
        app.run([&] { app.menuAt(pt); }, false);
      }
      return 0;
    }
    if (msg == WM_TIMER && w == menuTimer) {
      if (app.trayMenu.expired()) app.run([&] { app.releaseMenu(); }, false);
      return 0;
    }
    if (msg == WM_SETTINGCHANGE || msg == WM_THEMECHANGED || msg == WM_DWMCOMPOSITIONCHANGED)
      app.root.InvalidateArrange();
    if (msg == WM_DPICHANGED)
      SetTimer(h, 87, 90, nullptr);
    if (msg == WM_DISPLAYCHANGE || msg == WM_EXITSIZEMOVE ||
        (msg == WM_POWERBROADCAST &&
         (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND))) {
      SetTimer(h, 88, 250, nullptr);
    }
    if (msg == WM_TIMER && w == idleTimer) {
      // A queued tick may belong to an earlier hide/show cycle.
      if (app.inTray && GetTickCount64() >= app.reclaimAt) {
        KillTimer(h, idleTimer);
        app.run([&] { app.reclaimView(); }, false);
      }
      return 0;
    }
    if (msg == WM_TIMER && w == titleTimer) {
      app.advanceTitle();
      return 0;
    }
    if (msg == WM_TIMER && w == 88) {
      KillTimer(h, 88);
      if (app.inTray) { app.previewOnShow = true; return 0; }
      app.run([&] {
        app.preview();
        if (app.get<Grid>(L"Processes").Visibility() == Visibility::Visible)
          app.processes();
      });
      return 0;
    }
    if (msg == WM_TIMER && w == 87) {
      KillTimer(h, 87);
      if (app.inTray) { app.previewOnShow = true; return 0; }
      app.run([&] { app.preview(); });
      return 0;
    }
    if (msg == WM_NCDESTROY) {
      KillTimer(h, idleTimer);
      RemoveWindowSubclass(h, proc, 1);
    }
    return DefSubclassProc(h, msg, w, l);
  }
  FrameworkElement loadView(yy::locale::Language language, std::optional<accent::Choice> choice = {}) {
    auto old = yy::locale::active;
    try {
      yy::locale::active = language;
      auto view =
          Markup::XamlReader::Load(hstring(yy::locale::markup(choice.value_or(accent::Choice::read(state.global)).markup(xamlSource))))
              .as<FrameworkElement>();
      view.Language(yy::locale::tag(language));
      return view;
    } catch (...) {
      yy::locale::active = old;
      throw;
    }
  }

  void switchLanguage(yy::locale::Language language) { refreshAppearance(language, {}); }
  void refreshAppearance(yy::locale::Language language, std::optional<accent::Choice> choice) {
    if (!choice && language == yy::locale::active)
      return;
    const bool darkPaper = get<CheckBox>(L"DarkPaper").IsChecked().Value();
    std::map<S, hstring> texts;
    for (auto id :
         {L"SampleText", L"SaveName", L"Search", L"Exe"})
      texts[id] = get<TextBox>(id).Text();
    std::map<S, int> selections;
    for (auto id : {L"SampleFont", L"SampleSize", L"Filter", L"Scope",
                    L"RuleKind", L"SampleStyle"})
      selections[id] = get<ComboBox>(id).SelectedIndex();
    auto previous = yy::locale::active;
    auto next = loadView(language, choice);
    try {
      if (choice) {
        auto global = state.global;
        choice->write(global);
        state.write(std::move(global));
      } else if (!selfTest) {
        auto global = state.global;
        global.set(L"YeyeType", L"Language", yy::locale::tag(language));
        state.write(std::move(global));
      }
    } catch (...) {
      yy::locale::active = previous;
      sync();
      throw;
    }
    // Retain the same HWND, controller, INI history and unsaved draft.
    // Replace only the markup after the old ComboBox finishes its event.
    KillTimer(hwnd, 87);
    syncing = true;
    controls.clear();
    fonts.clear();
    root = next;
    win.Content(root);
    chrome.attach(win, root, appIcon(32));
    syncing = false;
    bind();
    sync();
    auto nav = get<NavigationView>(L"Nav");
    nav.SelectedItem(nav.MenuItems().GetAt(3));
    syncing = true;
    if (selections[L"SampleFont"] > 0)
      loadFonts();
    get<CheckBox>(L"DarkPaper").IsChecked(darkPaper);
    for (auto &[id, value] : texts)
      get<TextBox>(id.c_str()).Text(value);
    for (auto &[id, i] : selections) {
      auto box = get<ComboBox>(id.c_str());
      if (i >= 0 && unsigned(i) < box.Items().Size())
        box.SelectedIndex(i);
    }
    syncOptions();
    syncing = false;
    if (!selfTest)
      get<ComboBox>(choice ? L"AccentMode" : L"Language").Focus(FocusState::Programmatic);
  }
  struct TitlePan {
    uint32_t pointer{};
    float start{};
    double offset{};
    bool dragging{}, touching{}, backwards{};
    ULONGLONG last{};
  } titlePan;
  static constexpr UINT_PTR titleTimer = 89;
  void pauseTitle() {
    if (!hwnd) return;
    KillTimer(hwnd, titleTimer);
    titlePan.last = 0;
    if (inTray) return;
    if (!titlePan.dragging && !titlePan.touching &&
        get<Grid>(L"Tuner").Visibility() == Visibility::Visible &&
        edges.settings.AnimationsEnabled())
      SetTimer(hwnd, titleTimer, 1800, nullptr);
  }
  void advanceTitle() {
    KillTimer(hwnd, titleTimer);
    if (inTray) return;
    auto port = get<ScrollViewer>(L"TitleScroll");
    auto end = port.ScrollableWidth();
    if (end <= .5 || get<Grid>(L"Tuner").Visibility() != Visibility::Visible ||
        !edges.settings.AnimationsEnabled() || titlePan.dragging || titlePan.touching)
      return;
    if (editingName || IsIconic(hwnd) || !IsWindowVisible(hwnd)) {
      pauseTitle();
      return;
    }
    auto now = GetTickCount64();
    if (!titlePan.last) {
      titlePan.offset = port.HorizontalOffset();
      if (titlePan.offset >= end - .5) titlePan.backwards = true;
      if (titlePan.offset <= .5) titlePan.backwards = false;
    } else {
      // Keep subpixel progress even when the viewport rounds to device pixels.
      double step = 32. * std::min<ULONGLONG>(now - titlePan.last, 64) / 1000.;
      titlePan.offset = std::clamp(titlePan.offset + (titlePan.backwards ? -step : step), 0., end);
      port.ChangeView(titlePan.offset, nullptr, nullptr, true);
      if (titlePan.offset == 0 || titlePan.offset == end) {
        pauseTitle();
        return;
      }
    }
    titlePan.last = now;
    SetTimer(hwnd, titleTimer, 16, nullptr);
  }
  void bindTitle() {
    using Args = Input::PointerRoutedEventArgs;
    auto port = get<ScrollViewer>(L"TitleScroll");
    titlePan = {};
    auto resized = [this](auto &&, auto &&) { pauseTitle(); };
    port.SizeChanged(resized);
    get<TextBlock>(L"Editing").SizeChanged(resized);
    port.DirectManipulationStarted([this](auto &&, auto &&) {
      titlePan.touching = true;
      pauseTitle();
    });
    port.DirectManipulationCompleted([this](auto &&, auto &&) {
      titlePan.touching = false;
      pauseTitle();
    });
    auto listen = [&](auto event, auto handler) {
      port.AddHandler(event, box_value(Input::PointerEventHandler(handler)), true);
    };
    listen(UIElement::PointerPressedEvent(), [this](auto const &sender, Args const &e) {
      auto view = sender.template as<ScrollViewer>();
      auto point = e.GetCurrentPoint(view);
      if (view.ScrollableWidth() <= .5 || titlePan.dragging ||
          e.Pointer().PointerDeviceType() == Microsoft::UI::Input::PointerDeviceType::Touch ||
          !point.Properties().IsLeftButtonPressed() || !view.CapturePointer(e.Pointer())) return;
      titlePan.dragging = true;
      titlePan.pointer = e.Pointer().PointerId();
      titlePan.start = point.Position().X;
      titlePan.offset = view.HorizontalOffset();
      pauseTitle();
      e.Handled(true);
    });
    listen(UIElement::PointerMovedEvent(), [this](auto const &sender, Args const &e) {
      if (!titlePan.dragging || e.Pointer().PointerId() != titlePan.pointer) return;
      auto view = sender.template as<ScrollViewer>();
      auto x = titlePan.offset + titlePan.start - e.GetCurrentPoint(view).Position().X;
      view.ChangeView(std::clamp(x, 0., view.ScrollableWidth()), nullptr, nullptr, true);
      e.Handled(true);
    });
    auto finish = [this](auto const &sender, Args const &e) {
      if (!titlePan.dragging || e.Pointer().PointerId() != titlePan.pointer) return;
      titlePan.dragging = false;
      sender.template as<ScrollViewer>().ReleasePointerCapture(e.Pointer());
      pauseTitle();
    };
    listen(UIElement::PointerReleasedEvent(), finish);
    listen(UIElement::PointerCanceledEvent(), finish);
    listen(UIElement::PointerCaptureLostEvent(), finish);
  }
  bool editingName = false;
  void layoutHeading() {
    auto page = get<Grid>(L"Tuner");
    if (page.Visibility() != Visibility::Visible || page.ActualWidth() == 0) return;
    const auto preview = std::max(page.ColumnDefinitions().GetAt(0).ActualWidth() +
                                  page.ColumnSpacing(), get<SelectorBar>(L"Engine").ActualWidth());
    auto save = get<Button>(L"Save");
    auto status = get<TextBlock>(L"DraftStatus");
    auto gap = get<Grid>(L"ProfileHeading").ColumnSpacing();
    // Measure the unscrolled text, never the constrained viewport or current
    // button position. Only the space before Save can shrink.
    double natural = get<TextBlock>(L"Editing").ActualWidth() +
                     get<Button>(L"EditName").ActualWidth() + gap * 3;
    if (status.Visibility() == Visibility::Visible) {
      constexpr float unbounded = std::numeric_limits<float>::infinity();
      status.Measure({unbounded, unbounded});
      natural += status.DesiredSize().Width;
    }
    save.Margin({std::max(0., preview - natural), 0, 0, 0});
  }
  void updateHeading() {
    visible(L"DraftStatus", state.dirty());
    visible(L"Save", !editingName && state.dirty());
    layoutHeading();
  }
  void editName(bool on) {
    auto tip = get<TeachingTip>(L"NameTip");
    auto field = get<TextBox>(L"SaveName");
    editingName = on;
    if (on) {
      field.Text(state.path().stem().wstring());
      field.SelectAll();
    }
    updateHeading();
    tip.IsOpen(on);
    if (!on)
      get<Button>(L"EditName").Focus(FocusState::Programmatic);
  }
  void saveProfile(bool copy) {
    auto field = get<TextBox>(L"SaveName");
    if (editingName) {
      auto name = trim(str(field.Text()));
      try {
        if (copy)
          state.saveAs(name);
        else
          state.renameProfile(name);
      } catch (const Controller::NameConflict &) {
        note(tr(L"名称已存在"));
        field.Focus(FocusState::Programmatic);
        field.SelectAll();
        return;
      } catch (const std::invalid_argument &) {
        note(tr(name.empty() ? L"缺少方案名称" : L"文件名无效"));
        field.Focus(FocusState::Programmatic);
        return;
      }
      editName(false);
    } else
      state.save();
    sync();
#ifdef YY_MACTYPE_X64
    if (!state.backend.install.empty()) {
      note(tr(L"已保存，请在 MacType 中应用"));
      return;
    }
#endif
    note(tr(L"已保存"));
  }
  template <class F> void onCheck(const wchar_t *name, F handler) {
    auto box = get<CheckBox>(name);
    if (selfTest && (!box.IsTabStop() || box.IsThreeState()))
      throw std::runtime_error("Expected keyboard-accessible, two-state checkbox");
    // Let CheckBox and any sibling commands handle their own taps.
    // A transparent surface also hit-tests the empty part of the row.
    auto row = get<Grid>((S(name) + L"Row").c_str());
    // Width follows the visible WinUI square. The taller hit target would
    // underestimate its vertical clearance, especially when a label wraps.
    row.SizeChanged([target = make_weak(box)](Windows::Foundation::IInspectable const &sender,
                                              SizeChangedEventArgs const &args) {
      auto check = target.get();
      if (!check || args.NewSize().Height <= 0)
        return;
      auto grid = sender.as<Grid>();
      const auto border = grid.BorderThickness();
      const auto height = args.NewSize().Height - border.Top - border.Bottom;
      const auto gap = (height - check.Width()) / 2;
      const auto extra = std::max(0., gap - grid.Padding().Right);
      if (check.Margin().Right != extra)
        check.Margin({0, 0, extra, 0});
    });
    row.Background(Media::SolidColorBrush(Windows::UI::Color{0, 0, 0, 0}));
    row.Tapped([target = make_weak(box)](auto const &sender, Input::TappedRoutedEventArgs const &e) {
      auto check = target.get();
      if (!check || !check.IsEnabled())
        return;
      auto node = e.OriginalSource().try_as<DependencyObject>();
      while (node && node != sender) {
        if (node.try_as<ButtonBase>())
          return;
        node = Media::VisualTreeHelper::GetParent(node);
      }
      if (!node)
        return;
      e.Handled(true);
      check.Focus(FocusState::Pointer);
      check.IsChecked(!check.IsChecked().Value());
    });
    box.Checked(handler);
    box.Unchecked(handler);
  }
  bool editingAccent = false;
  bool updatingPalette = false;
  std::optional<unsigned> pendingAccent;

  void refreshPalette() {
    if (updatingPalette) return;
    auto value = accent::parse(str(get<TextBox>(L"AccentHex").Text()));
    get<Button>(L"AccentSave").IsEnabled(value.has_value());
    if (!value) return;
    get<Border>(L"AccentPreview").Background(Media::SolidColorBrush(colorOf(*value)));
    auto &colors = accent::fluentPalette;
    auto match = std::find(colors.begin(), colors.end(), *value);
    updatingPalette = true;
    get<GridView>(L"Palette").SelectedIndex(match == colors.end() ? -1 : int(match - colors.begin()));
    updatingPalette = false;
  }
  void openPalette() {
    auto tip = get<TeachingTip>(L"AccentTip");
    if (tip.IsOpen()) return;
    editingAccent = true;
    pendingAccent.reset();
    auto field = get<TextBox>(L"AccentHex");
    field.Text(accent::hex(accent::Choice::read(state.global).custom));
    refreshPalette();
    tip.IsOpen(true);
  }
  void applyAccent(accent::Choice choice) {
    if (!root.DispatcherQueue().TryEnqueue([this, strong = get_strong(), choice] {
      if (!exiting)
        run([&] { refreshAppearance(yy::locale::active, choice); });
    })) throw std::runtime_error("Cannot update accent");
  }
  void bindPalette() {
    auto tip = get<TeachingTip>(L"AccentTip");
    tip.Target(get<Button>(L"AccentChip"));
    auto palette = get<GridView>(L"Palette");
    for (auto rgb : accent::fluentPalette) {
      GridViewItem tile;
      const auto index = palette.Items().Size();
      Grid::SetRow(tile, index / 6);
      Grid::SetColumn(tile, index % 6);
      tile.Background(Media::SolidColorBrush(colorOf(rgb)));
      tile.Foreground(Media::SolidColorBrush(colorOf(accent::onColor(rgb))));
      auto label = hstring(accent::hex(rgb));
      Automation::AutomationProperties::SetName(tile, label);
      ToolTipService::SetToolTip(tile, box_value(label));
      palette.Items().Append(tile);
    }
    palette.SelectionChanged([this](auto const &, auto const &) {
      auto grid = get<GridView>(L"Palette");
      if (updatingPalette || grid.SelectedIndex() < 0) return;
      get<TextBox>(L"AccentHex").Text(accent::hex(accent::fluentPalette.at(grid.SelectedIndex())));
    });
    get<TextBox>(L"AccentHex").TextChanged([this](auto &&, auto &&) { refreshPalette(); });
    button(L"AccentChip", [this] { openPalette(); });
    button(L"AccentSave", [this] {
      pendingAccent = accent::parse(str(get<TextBox>(L"AccentHex").Text()));
      if (pendingAccent) get<TeachingTip>(L"AccentTip").IsOpen(false);
    });
    button(L"AccentCancel", [this] { get<TeachingTip>(L"AccentTip").IsOpen(false); });
    tip.Closed([this](auto const &sender, auto const &) {
      if (sender != get<TeachingTip>(L"AccentTip") || !editingAccent) return;
      editingAccent = false;
      if (pendingAccent) {
        applyAccent({1, *pendingAccent});
        pendingAccent.reset();
      } else {
        get<ComboBox>(L"AccentMode").SelectedIndex(accent::Choice::read(state.global).mode);
      }
    });
  }
  std::optional<Ini> restoreBase;
  void updateRestoreLinks() {
    if (!restoreBase) restoreBase = state.defaults();
    const auto &base = *restoreBase;
    const auto &p = state.draft;
    auto show = [this](const S &id, bool changed) {
      visible((L"Restore" + id).c_str(), changed);
    };
    const auto family = overrideFamily();
    const auto selected = selectedFamily();
    show(L"Specific", !selected.empty() &&
         family.empty() != base.get(L"Individual", selected).empty());
    const auto current = yy::font::Options::read(p, family.empty() ? S{} : p.get(L"Individual", family));
    // Empty slots in a font override inherit the current global values.
    const auto original = family.empty() ? yy::font::Options::read(base)
        : yy::font::Options::read(p, base.get(L"Individual", family));
    show(L"NormalWeight", current.normal != original.normal);
    show(L"BoldWeight", current.bold != original.bold);
    show(L"ItalicSlant", current.italic != original.italic);
    show(L"Hinting", current.hint != original.hint);
    show(L"GridFit", std::min(2, current.hint) != std::min(2, original.hint));
    show(L"AA", current.aa != original.aa);
    auto order = [](int aa) { return aa >= 2 && aa <= 5 ? 1 + aa % 2 : 0; };
    show(L"PixelOrder", order(current.aa) != order(original.aa));
    show(L"Kerning", bool(current.kerning) != bool(original.kerning));
    const auto sec = section();
    auto gamma = [&](const Ini &ini) {
      return sec == L"DirectWrite" ? directWriteGamma(ini) : ini.number(sec, L"GammaValue", 1.5);
    };
    show(L"Gamma", std::abs(gamma(p) - gamma(base)) > 0.000001);
    show(L"Contrast", p.number(sec, L"Contrast", 1) != base.number(sec, L"Contrast", 1));
    for (auto id : {L"TextTuning", L"TextTuningR", L"TextTuningG", L"TextTuningB",
                    L"MaxHeight", L"GammaMode", L"BolderMode", L"HintSmallFont"})
      show(id, p.number(L"General", id, 0) != base.number(L"General", id, 0));
    auto changed = [&](const wchar_t *key, int fallback = 0) {
      return p.number(L"General", key, fallback) != base.number(L"General", key, fallback);
    };
    show(L"Weight", changed(L"RenderWeight", 1));
    show(L"Sub", changed(L"FontSubstitutes"));
    show(L"NativeEnabled", changed(L"DirectWrite", 1));
    show(L"Level", p.number(L"DirectWrite", L"ClearTypeLevel", 1) !=
                   base.number(L"DirectWrite", L"ClearTypeLevel", 1));
    show(L"RenderingMode", p.number(L"DirectWrite", L"RenderingMode", 5) !=
                           base.number(L"DirectWrite", L"RenderingMode", 5));
    show(L"LcdFilter", tuning::filter(p) != tuning::filter(base));
    show(L"Weights", p.get(L"General", L"LcdFilterWeight") != base.get(L"General", L"LcdFilterWeight"));
    using Pair = yy::font::ShadowPair;
    auto shadow = Pair::parse(p.get(L"General", L"Shadow"));
    auto baseline = Pair::parse(base.get(L"General", L"Shadow"));
    auto defaults = baseline.value_or(Pair{});
    show(L"Shadow", shadow.has_value() != baseline.has_value());
    show(L"OffsetX", shadow && shadow->x != defaults.x);
    show(L"OffsetY", shadow && shadow->y != defaults.y);
    show(L"Opacity", shadow && shadow->opacity != defaults.opacity);
    show(L"Shade", shadow && shadow->color != defaults.color);
    show(L"DualShadow", shadow && shadow->dual != defaults.dual);
    show(L"SecondOpacity", shadow && shadow->dual && shadow->secondOpacity != defaults.secondOpacity);
    show(L"SecondShade", shadow && shadow->dual && shadow->secondColor != defaults.secondColor);
    show(L"SampleFont", !selected.empty());
    show(L"SampleStyle", get<ComboBox>(L"SampleStyle").SelectedIndex() > 0);
    show(L"SampleSize", get<ComboBox>(L"SampleSize").SelectedIndex() != yy::preview::normalSize);
    show(L"SampleText", !get<TextBox>(L"SampleText").Text().empty());
    show(L"DarkPaper", get<CheckBox>(L"DarkPaper").IsChecked().Value());
  }
  void restoreItem(const S &id) {
    if (id == L"SampleFont" || id == L"SampleStyle" || id == L"SampleSize") {
      get<ComboBox>(id.c_str()).SelectedIndex(id == L"SampleSize" ? yy::preview::normalSize : 0);
      return;
    }
    if (id == L"SampleText") return get<TextBox>(L"SampleText").Text(L"");
    if (id == L"DarkPaper") return get<CheckBox>(L"DarkPaper").IsChecked(false);

    const auto base = state.defaults();
    auto next = state.draft;
    tuning::resetOne(next, base, id, section(),
                     id == L"Specific" ? selectedFamily() : overrideFamily());
    if (id == L"Shadow" && next.lines != state.draft.lines)
      shadowDraft = yy::font::ShadowPair::parse(base.get(L"General", L"Shadow"))
                        .value_or(yy::font::ShadowPair{});
    state.edit(std::move(next));
    sync();
  }
  void bindRestore() {
    using Automation::AutomationProperties;
    for (auto id : {
        L"NormalWeight", L"BoldWeight", L"ItalicSlant", L"BolderMode", 
        L"Shadow", L"OffsetX", L"OffsetY", L"Opacity", 
        L"Shade", L"DualShadow", L"SecondOpacity", L"SecondShade", 
        L"AA", L"Hinting", L"TextTuning", L"TextTuningR", 
        L"TextTuningG", L"TextTuningB", L"LcdFilter", L"Weights", 
        L"GammaMode", L"NativeEnabled", L"PixelOrder", L"GridFit", 
        L"RenderingMode", L"Gamma", L"Contrast", L"Weight", 
        L"Level", L"MaxHeight", L"HintSmallFont", L"Kerning", 
        L"Sub", L"SampleFont", 
        L"SampleStyle", L"SampleSize", L"SampleText", L"Specific", 
        L"DarkPaper"}) {
      auto name = L"Restore" + S(id);
      auto link = get<Button>(name.c_str());
      auto label = AutomationProperties::GetName(link);
      auto hint = hstring(S(tr(L"恢复默认值")) + L" · " + str(label));
      AutomationProperties::SetName(link, hint);
      ToolTipService::SetToolTip(link, box_value(hint));
      button(name.c_str(), [this, id] { restoreItem(id); });
    }
    auto tip = get<TeachingTip>(L"ResetTip");
    tip.Target(get<Button>(L"Reset"));
    button(L"Reset", [this] {
      get<TeachingTip>(L"ResetTip").IsOpen(true);
    });
    button(L"CancelReset", [this] { get<TeachingTip>(L"ResetTip").IsOpen(false); });
    button(L"ConfirmReset", [this] {
      get<TeachingTip>(L"ResetTip").IsOpen(false);
      auto base = state.defaults();
      auto next = state.active;
      tuning::reset(next, base);
      shadowDraft = {};
      state.edit(std::move(next));
      sync();
    });
  }
  void bind() {
#ifdef YY_MACTYPE_X64
    button(L"MacAction", [this] { macWizard(); });
#endif
    edges.attach(root);
    bindTitle();
    for (auto id : {L"Editing", L"EditName", L"DraftStatus", L"Engine", L"Save"})
      get<FrameworkElement>(id).SizeChanged([this](auto &&, auto &&) { layoutHeading(); });
    // Each pair uses identical pixel extents. Pan the samples together inside
    // the stationary papers, leaving labels and corners in the viewport.
    auto linkProof = [this](const wchar_t *from, const wchar_t *to) {
      get<ScrollViewer>(from).ViewChanged(
          [peer = winrt::make_weak(get<ScrollViewer>(to))](
              winrt::Windows::Foundation::IInspectable const &sender, auto const &) {
            auto source = sender.as<ScrollViewer>();
            if (auto target = peer.get()) {
              const double x = std::min(source.HorizontalOffset(), target.ScrollableWidth());
              if (std::abs(target.HorizontalOffset() - x) > 0.01)
                target.ChangeView(x, nullptr, nullptr, true);
            }
          });
    };
    linkProof(L"BeforeScroll", L"AfterScroll");
    linkProof(L"AfterScroll", L"BeforeScroll");
    get<Grid>(L"SampleMetrics").SizeChanged(
        [this](auto const &, SizeChangedEventArgs const &args) {
          const bool stacked = args.NewSize().Width < 480;
          auto size = get<Grid>(L"SizeField");
          Grid::SetColumnSpan(get<Grid>(L"WeightField"), stacked ? 2 : 1);
          Grid::SetRow(size, stacked ? 1 : 0);
          Grid::SetColumn(size, stacked ? 0 : 1);
          Grid::SetColumnSpan(size, stacked ? 2 : 1);
          auto cols = size.ColumnDefinitions();
          cols.GetAt(0).Width(stacked ? GridLength{82, GridUnitType::Pixel}
                                     : GridLength{1, GridUnitType::Star});
          cols.GetAt(1).Width(stacked ? GridLength{1, GridUnitType::Star}
                                     : GridLength{148, GridUnitType::Pixel});
        });
    get<Grid>(L"Tuner").SizeChanged(
        [this](auto const &, SizeChangedEventArgs const &args) {
          auto page = get<Grid>(L"Tuner");
          auto left = page.ColumnDefinitions().GetAt(0).ActualWidth();
          auto tabs = get<SelectorBar>(L"Engine");
          const auto inset = std::max(0.0, tabs.ActualWidth() - left - page.ColumnSpacing());
          get<TextBlock>(L"PreviewHeading").Margin({inset, -6, 0, 0});
          layoutHeading();
          const bool shortPage = args.NewSize().Height < 570;
          page.RowSpacing(shortPage ? 8 : 12);
          get<StackPanel>(L"PreviewPane").Spacing(shortPage ? 8 : 16);
        });
    auto sampleFont = get<ComboBox>(L"SampleFont");
    sampleFont.Items().Append(box_value(hstring(tr(L"自动选择"))));
    sampleFont.SelectedIndex(0);
    auto sampleSize = get<ComboBox>(L"SampleSize");
    for (auto size : yy::preview::sizes)
      sampleSize.Items().Append(box_value(hstring(std::to_wstring(size))));
    sampleSize.SelectedIndex(yy::preview::normalSize);
    quick::attach(get<Grid>(L"SampleSizeSteps"), sampleSize);
    for (auto id :
         {L"NormalWeight", L"BoldWeight", L"ItalicSlant", L"OffsetX",
          L"OffsetY", L"Opacity", L"SecondOpacity", L"TextTuning",
          L"TextTuningR", L"TextTuningG", L"TextTuningB", L"MaxHeight"})
      quick::attach(get<Grid>((S(id) + L"Steps").c_str()), get<NumberBox>(id));
    get<Grid>(L"SliderRows").SizeChanged(
        [](winrt::Windows::Foundation::IInspectable const &sender,
           SizeChangedEventArgs const &args) {
          auto grid = sender.as<Grid>();
          auto columns = grid.ColumnDefinitions();
          // Reserve the stepper before wrapping unusually long labels.
          columns.GetAt(0).MaxWidth(std::max(
              0.0, args.NewSize().Width - columns.GetAt(1).ActualWidth() -
                       columns.GetAt(2).MinWidth() - 2 * grid.ColumnSpacing()));
        });
    for (auto id : {L"Gamma", L"Contrast", L"Weight", L"Level"})
      quick::attach(get<Grid>((S(id) + L"Steps").c_str()), get<Slider>(id));
    auto tip = get<TeachingTip>(L"NameTip");
    tip.Target(get<Button>(L"EditName"));
    tip.Closed([this](TeachingTip const &sender, auto const &) {
      if (sender.IsOpen() || sender != get<TeachingTip>(L"NameTip"))
        return;
      editingName = false;
      get<TextBox>(L"SaveName").Text(L"");
      updateHeading();
    });
    get<TextBox>(L"SaveName").Loaded([](auto const &sender, auto const &) {
      auto field = sender.template as<TextBox>();
      field.Focus(FocusState::Programmatic);
      field.SelectAll();
    });
    button(L"RenameSave", [this] { saveProfile(false); });
    button(L"CancelName", [this] { editName(false); });
    button(L"EditName", [this] { editName(true); });
    get<TextBox>(L"SaveName")
        .KeyDown([this](auto &&, Input::KeyRoutedEventArgs const &args) {
          using Key = Windows::System::VirtualKey;
          if (args.Key() != Key::Escape && args.Key() != Key::Enter)
            return;
          args.Handled(true);
          run([&] {
            if (args.Key() == Key::Escape)
              editName(false);
            else
              saveProfile(false);
          });
        });
    auto nav = get<NavigationView>(L"Nav");
    nav.SelectedItem(nav.MenuItems().GetAt(0));
    button(L"Tune", [nav] { nav.SelectedItem(nav.MenuItems().GetAt(1)); });
    nav.SelectionChanged([this](auto sender, auto) {
      run([&] {
        uint32_t index = 0;
        sender.MenuItems().IndexOf(sender.SelectedItem(), index);
        edges.select(index);
        if (index != 1 && editingName) editName(false);
        int i = 0;
        for (auto name : {L"Wizard", L"Tuner", L"Processes", L"Settings"})
          get<FrameworkElement>(name).Visibility(
              i++ == index ? Visibility::Visible : Visibility::Collapsed);
        pauseTitle();
        if (index == 2)
          processes();
        else if (index < 2)
          preview();
      });
    });
    auto combo = [this](const wchar_t *name, auto action) {
      get<ComboBox>(name).SelectionChanged(
          [this, action, name](auto &&, auto &&) {
            int index = get<ComboBox>(name).SelectedIndex();
            if (index >= 0)
              run([&] { action(index); });
          });
    };
    combo(L"Profile", [this](int i) { choose(i); });
    combo(L"Mode", [this](int i) {
      if (i == 2 && !available()) {
        sync();
        note(tr(L"服务未运行"));
        return;
      }
      state.setting(L"Manual", i);
    });
    bindPalette();
    combo(L"AccentMode", [this](int i) {
      auto old = accent::Choice::read(state.global);
      if (i == old.mode || i > 2) return;
      if (i == 1) {
        root.DispatcherQueue().TryEnqueue([this, strong = get_strong()] {
          if (!exiting) run([&] { openPalette(); });
        });
      } else {
        applyAccent({i, old.custom});
      }
    });
    combo(L"Theme", [this](int i) {
      state.setting(L"Theme", i);
      root.RequestedTheme((ElementTheme)i);
    });
    combo(L"Language", [this](int i) {
      if (i > 2 || i == int(yy::locale::active))
        return;
      if (!root.DispatcherQueue().TryEnqueue([this, strong = get_strong(), i] {
            if (!exiting)
              run([&] { switchLanguage(yy::locale::Language(i)); });
          }))
        throw std::runtime_error("Cannot update language");
    });
    auto selectEngine = [this](int i) {
      if (i == api) return;
      api = i;
      sync();
      get<ScrollViewer>(L"Parameters").ChangeView(nullptr, 0., nullptr, true);
    };
    combo(L"Api", selectEngine);
    get<SelectorBar>(L"Engine").SelectionChanged(
        [this, selectEngine](SelectorBar const &bar, auto &&) {
          run([&] {
            uint32_t index{};
            if (bar.Items().IndexOf(bar.SelectedItem(), index))
              selectEngine(int(index));
          });
        });
    auto edit = [this](S section, S field, S value) {
      auto p = state.draft;
      p.set(section, field, value);
      state.edit(p);
      SetTimer(hwnd, 87, 90, nullptr);
    };
    auto queueSample = [this] { SetTimer(hwnd, 87, 90, nullptr); };
    sampleSize.SelectionChanged([this, queueSample](auto &&, auto &&) {
      if (!syncing) queueSample();
    });
    combo(L"SampleFont", [this](int) { updateOptions(); });
    combo(L"SampleStyle", [queueSample](int) { queueSample(); });
    combo(L"AA", [this](int i) { changeStyle(1, i == 7 ? -1 : i); });
    combo(L"Hinting", [this](int i) { changeStyle(0, i); });
    combo(L"BolderMode", [edit](int i) {
      edit(L"General", L"BolderMode", std::to_wstring(i));
    });
    onCheck(L"NativeEnabled", [this, edit](auto &&, auto &&) {
      run([&] {
        edit(L"General", L"DirectWrite",
             get<CheckBox>(L"NativeEnabled").IsChecked().Value() ? L"1" : L"0");
        updateOptions();
      });
    });
    combo(L"GridFit", [this](int i) { changeStyle(0, i); });
    combo(L"PixelOrder", [this](int i) {
      auto aa = state.draft.number(L"General", L"AntiAliasMode", 0);
      changeStyle(1, !i ? 0 : ((aa == 4 || aa == 5) ? 3 : 1) + i);
    });
    combo(L"RenderingMode", [this, edit](int i) {
      edit(L"DirectWrite", L"RenderingMode", std::to_wstring(i));
      updateOptions();
    });
    combo(L"GammaMode", [this, edit](int i) {
      edit(L"General", L"GammaMode", std::to_wstring(i - 1));
      get<Slider>(L"Gamma").IsEnabled(i == 1);
    });
    combo(L"LcdFilter", [this](int i) {
      auto p = state.draft;
      tuning::filter(p, i);
      state.edit(std::move(p));
      updateOptions();
    });
    get<TextBox>(L"Weights").TextChanged([this, edit](auto &&, auto &&) {
      run([&] {
        auto text = str(get<TextBox>(L"Weights").Text());
        if (!yy::font::tuple<5>(text, 0, 255)) {
          note(tr(L"权重无效"));
          return;
        }
        edit(L"General", L"LcdFilterWeight", text);
      });
    });
    onCheck(L"Specific", [this](auto &&, auto &&) {
      run([&] {
        auto name = selectedFamily();
        if (name.empty())
          return;
        auto p = state.draft;
        if (get<CheckBox>(L"Specific").IsChecked().Value())
          p.set(L"Individual", name, L",,,,,");
        else
          p.eraseField(L"Individual", name);
        state.edit(std::move(p));
        updateOptions();
      });
    });
    onCheck(L"Kerning", [this](auto &&, auto &&) {
      run([&] {
        changeStyle(5, get<CheckBox>(L"Kerning").IsChecked().Value());
      });
    });
    onCheck(L"HintSmallFont", [this, edit](auto &&, auto &&) {
      run([&] {
        edit(L"General", L"HintSmallFont",
             get<CheckBox>(L"HintSmallFont").IsChecked().Value() ? L"1" : L"0");
      });
    });
    for (size_t i = 2; i <= 4; ++i) {
      get<NumberBox>(yy::font::settings[i].name)
          .ValueChanged([this, i](auto &&, auto args) {
            run([&] {
              if (!std::isfinite(args.NewValue()))
                return updateOptions();
              changeStyle(i, int(std::lround(args.NewValue())));
            });
          });
    }
    for (auto name : {L"TextTuning", L"TextTuningR", L"TextTuningG",
                      L"TextTuningB", L"MaxHeight"}) {
      get<NumberBox>(name).ValueChanged([this, name, edit](auto &&, auto args) {
        run([&] {
          if (!std::isfinite(args.NewValue()))
            return updateOptions();
          edit(L"General", name, std::to_wstring(std::lround(args.NewValue())));
        });
      });
    }
    onCheck(L"DarkPaper", [this](auto &&, auto &&) {
      run([this] { preview(); });
    });
    button(L"Shade", [this] { chooseColor(false); });
    button(L"SecondShade", [this] { chooseColor(true); });
    auto shadow = [this] {
      auto p = state.draft;
      if (!get<CheckBox>(L"Shadow").IsChecked().Value())
        p.eraseField(L"General", L"Shadow");
      else {
        auto x = get<NumberBox>(L"OffsetX").Value(),
             y = get<NumberBox>(L"OffsetY").Value(),
             a = get<NumberBox>(L"Opacity").Value();
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(a))
          return updateOptions();
        auto b = get<NumberBox>(L"SecondOpacity").Value();
        if (!std::isfinite(b))
          return updateOptions();
        auto pair = shadowDraft;
        pair.x = std::lround(x);
        pair.y = std::lround(y);
        pair.opacity = std::lround(a);
        pair.dual = get<CheckBox>(L"DualShadow").IsChecked().Value();
        pair.secondOpacity = std::lround(b);
        p.set(L"General", L"Shadow", pair.serialize());
      }
      state.edit(std::move(p));
      updateOptions();
    };
    for (auto name : {L"Shadow", L"DualShadow"}) {
      auto changed = [this, shadow](auto &&, auto &&) { run(shadow); };
      onCheck(name, changed);
    }
    for (auto id : {L"OffsetX", L"OffsetY", L"Opacity", L"SecondOpacity"})
      get<NumberBox>(id).ValueChanged(
          [this, shadow](auto &&, auto &&) { run(shadow); });
    get<TextBox>(L"SampleText")
        .TextChanged([this, queueSample](auto &&, auto &&) {
          if (!syncing)
            queueSample();
        });
    get<Slider>(L"Level").ValueChanged([this, edit](auto &&, auto args) {
      run([&] {
        edit(L"DirectWrite", L"ClearTypeLevel",
             std::to_wstring(args.NewValue() / 100.));
      });
    });
    for (auto name : {L"Gamma", L"Contrast", L"Weight"})
      get<Slider>(name).ValueChanged([this, edit, name](auto &&, auto args) {
        run([&] {
          edit(section(),
               S(name) == L"Gamma"    ? L"GammaValue"
               : S(name) == L"Weight" ? L"RenderWeight"
                                      : L"Contrast",
               std::to_wstring(args.NewValue()));
        });
      });

    onCheck(L"Sub", [this, edit](auto &&, auto &&) {
      run([&] {
        bool on = get<CheckBox>(L"Sub").IsChecked().Value();
        edit(L"General", L"FontSubstitutes", on ? L"1" : L"0");
        refreshMappings();
        get<StackPanel>(L"FontMapping")
            .Visibility(on ? Visibility::Visible : Visibility::Collapsed);
      });
    });
    bindMappings();
    bindRestore();
    button(L"Save", [this] { saveProfile(false); });
    button(L"SaveAs", [this] { saveProfile(true); });
    button(L"Rollback", [this] {
      if (discard()) {
        auto backup = state.path();
        backup += L".bak";
        state.edit(Ini::read(backup));
        if (editingName) editName(false);
        state.save();
        sync();
        note(tr(L"已恢复上一版本"));
      }
    });
    button(L"Restart", [this] { restart(); });
    onCheck(L"Enabled", [this](auto &&, auto &&) {
      run([&] { toggle(); });
    });
    onCheck(L"Hide", [this](auto &&, auto &&) {
      run([&] { state.setting(L"Hide", get<CheckBox>(L"Hide").IsChecked().Value()); });
    });
    onCheck(L"Startup", [this](auto &&, auto &&) {
      if (selfTest) return;
      run([&] {
        bool on = get<CheckBox>(L"Startup").IsChecked().Value();
        S path = L"\"" + executable().wstring() + L"\"";
        auto k = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
#ifdef YY_MACTYPE_X64
        auto startupName = L"YeyeType.x64";
#else
        auto startupName = L"YeyeType";
#endif
        auto err =
            on ? RegSetKeyValueW(HKEY_CURRENT_USER, k, startupName, REG_SZ,
                                 path.c_str(), DWORD((path.size() + 1) * 2))
               : RegDeleteKeyValueW(HKEY_CURRENT_USER, k, startupName);
        if (err && err != ERROR_FILE_NOT_FOUND)
          throw_hresult(HRESULT_FROM_WIN32(err));
        state.setting(L"Startup", on);
      });
    });
    onCheck(L"White", [this](auto &&, auto &&) {
      run([&] {
        state.setting(L"AllowOnly",
                      get<CheckBox>(L"White").IsChecked().Value());
      });
    });
    button(L"Folder", [this] {
      auto dir = state.dir;
#ifdef YY_MACTYPE_X64
      if (!state.backend.install.empty()) dir = state.backend.install;
#endif
      ShellExecuteW(hwnd, L"open", dir.c_str(), nullptr, nullptr,
                    SW_SHOW);
    });
    button(L"Refresh", [this] { processes(); });
    combo(L"Filter", [this](int) { processes(false); });
    for (auto id : {L"Scope", L"RuleKind"})
      combo(id, [this](int) { updateRule(); });
    get<TextBox>(L"Exe").TextChanged(
        [this](auto &&, auto &&) { run([&] { updateRule(); }); });
    get<TextBox>(L"Search").TextChanged(
        [this](auto &&, auto &&) { run([&] { processes(false); }); });
    get<ListView>(L"List").SelectionChanged([this](auto &&, auto &&) {
      run([&] {
        int i = get<ListView>(L"List").SelectedIndex();
        if (i >= 0 && size_t(i) < processRows.size()) {
          auto selected = processRows[i];
          syncing = true;
          get<TextBox>(L"Exe").Text(selected.name);
          if (selected.scope) {
            get<ComboBox>(L"Scope").SelectedIndex(selected.scope == 2 ? 1 : 0);
            get<ComboBox>(L"RuleKind").SelectedIndex(int(selected.first));
          }
          syncing = false;
          updateRule();
        }
      });
    });
    for (bool add : {true, false})
      button(add ? L"Exclude" : L"Remove", [this, add] {
        bool local = get<ComboBox>(L"Scope").SelectedIndex() == 1;
        applyRule(str(get<TextBox>(L"Exe").Text()), local, add, selectedRule());
      });
  }
  // Export just the application's XAML tree, without activating the window,
  // capturing the desktop or changing the user's preferences.
  winrt::fire_and_forget renderTest() {
    auto keepAlive = get_strong();
    try {
      auto nav = get<NavigationView>(L"Nav");
      bool tabMisaligned = false;
      auto capture = [&](int page, int width, int height, double scale,
                         ElementTheme theme,
                         S stem) -> Windows::Foundation::IAsyncAction {
        viewScale = scale;
        root.RequestedTheme(theme);
        nav.SelectedItem(nav.MenuItems().GetAt(page));
        preview();
        root.Width(width);
        root.Height(height);
        root.Measure({float(width), float(height)});
        root.Arrange({0, 0, float(width), float(height)});
        root.UpdateLayout();
        // Let native popup teardown, selection, and the first virtualized
        // list realization settle before capturing a newly attached tree.
        winrt::apartment_context uiThread;
        co_await winrt::resume_after(std::chrono::milliseconds(420));
        co_await uiThread;
        root.UpdateLayout();
        auto header = get<Controls::TitleBar>(L"WindowHeader");
        trace("Header/nav " + std::to_string(header.ActualWidth()) + "x" +
              std::to_string(header.ActualHeight()) + ", " +
              std::to_string(nav.ActualWidth()) + "x" +
              std::to_string(nav.ActualHeight()));
        if (header.ActualHeight() < 47 || header.ActualHeight() > 50 ||
            nav.ActualWidth() <= 0 ||
            nav.ActualHeight() > header.ActualHeight() + 1)
          throw std::runtime_error("Title bar layout failed");
        auto tabBounds = [&](uint32_t index) {
          auto tab = nav.MenuItems().GetAt(index).as<NavigationViewItem>();
          if (!tab.IsLoaded() || tab.ActualWidth() <= 0)
            throw std::runtime_error("Top tab collapsed");
          return tab.TransformToVisual(header).TransformBounds(
              {0, 0, float(tab.ActualWidth()), float(tab.ActualHeight())});
        };
        auto first = tabBounds(0), last = tabBounds(3);
        auto current = tabBounds(page);
        auto group = get<StackPanel>(L"TabGroup");
        auto segment = get<StackPanel>(L"TabSelection");
        auto pos = [&](StackPanel const &panel) {
          return panel.TransformToVisual(header).TransformPoint({0, 0});
        };
        const auto tolerance = 1. / root.XamlRoot().RasterizationScale();
        // The native hover/press fill must fit each segment, including the
        // first and last tabs after the strip switches to its compact layout.
        for (uint32_t i = 0; i < nav.MenuItems().Size(); ++i) {
          auto tab = nav.MenuItems().GetAt(i).as<NavigationViewItem>();
          auto frame = Media::VisualTreeHelper::GetChild(tab, 0).as<Grid>();
          auto presenter = frame.FindName(L"NavigationViewItemPresenter").as<FrameworkElement>();
          auto plate = Media::VisualTreeHelper::GetChild(presenter, 0).as<Grid>();
          auto corner = plate.TransformToVisual(header).TransformPoint({0, 0});
          auto bounds = tabBounds(i);
          if (plate.CornerRadius() != segment.CornerRadius() ||
              std::abs(corner.X - bounds.X) > tolerance ||
              std::abs(corner.Y - pos(group).Y) > tolerance ||
              std::abs(plate.ActualWidth() - bounds.Width) > tolerance ||
              std::abs(plate.ActualHeight() - group.ActualHeight()) > tolerance)
            throw std::runtime_error("Tab pointer feedback extends outside segment");
        }
        auto verifyCheck = [&](const wchar_t *name) {
          auto row = get<Grid>((S(name) + L"Row").c_str());
          auto box = get<CheckBox>(name);
          auto visual = Media::VisualTreeHelper::GetChild(box, 0).as<FrameworkElement>();
          auto square = visual.FindName(L"NormalRectangle").as<FrameworkElement>();
          auto point = square.TransformToVisual(row).TransformPoint({0, 0});
          auto top = point.Y - row.BorderThickness().Top;
          auto bottom = row.ActualHeight() - point.Y - square.ActualHeight();
          auto right = row.ActualWidth() - point.X - square.ActualWidth();
          if (square.ActualWidth() <= 0 || std::abs(top - right) > tolerance ||
              std::abs(bottom - right) > tolerance)
            throw std::runtime_error("Uneven checkbox gap: " + to_string(hstring(name)));
        };
#ifndef YY_MACTYPE_X64
        if (page == 0) verifyCheck(L"Enabled");
#endif
        if (page == 1) verifyCheck(L"DarkPaper");
        if (page == 3) {
          verifyCheck(L"Startup");
          verifyCheck(L"Hide");
#ifndef YY_MACTYPE_X64
          verifyCheck(L"White");
#endif
        }
        if (std::abs(pos(group).X - first.X) > tolerance ||
            std::abs(pos(group).X + group.ActualWidth() - last.X - last.Width) > tolerance ||
            std::abs(pos(segment).X - current.X) > tolerance ||
            std::abs(segment.ActualWidth() - current.Width) > tolerance ||
            pos(segment).Y != pos(group).Y || group.ActualHeight() <= 0 ||
            segment.ActualHeight() != group.ActualHeight())
          throw std::runtime_error("Tab surface does not match native tab bounds");
        if (page == 0) {
          auto card = get<StackPanel>(L"WizardOptions");
          auto control = get<ComboBox>(L"Profile");
          auto field = control.TransformToVisual(card).TransformPoint({0, 0});
          auto inset = unbox_value<double>(Resources().Lookup(box_value(L"FormInset")));
          trace("Card radius " + std::to_string(card.CornerRadius().BottomRight) +
                " control " + std::to_string(control.CornerRadius().BottomRight) +
                " gaps " + std::to_string(card.ActualWidth() - field.X - control.ActualWidth()) +
                ", " + std::to_string(card.ActualHeight() - field.Y - control.ActualHeight()));
          if (group.Background() != card.Background() ||
              group.BorderBrush() != card.BorderBrush() ||
              group.CornerRadius() != card.CornerRadius() ||
              segment.CornerRadius() != card.CornerRadius())
            throw std::runtime_error("Shared form theme mismatch");
          if (std::abs(card.ActualWidth() - field.X - control.ActualWidth() - inset) > tolerance ||
              std::abs(card.ActualHeight() - field.Y - control.ActualHeight() - inset) > tolerance)
            throw std::runtime_error("Profile and card spacing mismatch");
        }
        auto strip = get<ScrollViewer>(L"TabStrip");
        auto bounds = strip.TransformToVisual(header).TransformPoint({0, 0});
        const auto caption = win.AppWindow().TitleBar();
        const double dpi = root.XamlRoot().RasterizationScale();
        auto logo = get<Controls::Image>(L"HeaderIcon");
        double start = logo.TransformToVisual(header).TransformPoint({0, 0}).X + logo.ActualWidth();
        double end = header.ActualWidth() - caption.RightInset() / dpi;
        double center = (first.X + last.X + last.Width) / 2;
        bool compact = end - start < 590 || strip.ExtentWidth() + 96 > end - start;
        trace("Tab viewport " + std::to_string(bounds.X) + " center " + std::to_string(center));
        if (bounds.X + strip.ActualWidth() > end - 45 ||
            (compact ? std::abs(bounds.X - start - 10) : std::abs(center - (start + end + std::max(0., (caption.RightInset() / dpi / 3 - 10) / 2)) / 2)) > 3)
          tabMisaligned = true;
        for (auto id : {L"WizardPaper", L"BeforePaper", L"AfterPaper"}) {
          auto paper = get<Border>(id);
          auto brush = paper.Background().as<Media::SolidColorBrush>();
          if (brush.Color().A != 255 || brush.Opacity() != 1 ||
              paper.Opacity() != 1)
            throw std::runtime_error("Preview background must be opaque");
        }
        if (page == 2) {
          auto items = get<ListView>(L"List");
          if (!items.Items().Size() || items.ActualHeight() < 1)
            throw std::runtime_error("Process list layout failed");
          items.ScrollIntoView(items.Items().GetAt(0));
          items.UpdateLayout();
        }
        if (page == 1) {
          for (auto id :
               {L"BeforeLatin", L"AfterLatin", L"BeforeHan", L"AfterHan"}) {
            auto image = get<Controls::Image>(id);
            if (image.Visibility() == Visibility::Collapsed)
              continue;
            auto bitmap = image.Source().as<Media::Imaging::WriteableBitmap>();
            if (std::abs(image.Width() * scale - bitmap.PixelWidth()) > .01 ||
                std::abs(image.Height() * scale - bitmap.PixelHeight()) > .01)
              throw std::runtime_error("Preview image scale mismatch");
          }
        }
        Media::Imaging::RenderTargetBitmap sample;
        // A Window that has never been activated can have a null XamlRoot.
        const double actual = std::max(1., GetDpiForWindow(hwnd) / 96.);
        trace("Rendering " + to_string(hstring(stem)) +
              " device scale=" + std::to_string(actual));
        co_await sample.RenderAsync(root,
                                    int(std::lround(width * scale / actual)),
                                    int(std::lround(height * scale / actual)));
        auto pixels = co_await sample.GetPixelsAsync();
        yy::Image img(sample.PixelWidth(), sample.PixelHeight());
        if (pixels.Length() != img.pixels.size() * 4)
          throw std::runtime_error("Unexpected pixel size");
        memcpy(img.pixels.data(), pixels.data(), pixels.Length());
        // RenderTargetBitmap excludes DWM. Uncovered areas must match
        // the active theme's tint alpha, even for tints above 50%.
        if (chrome.hasAcrylic() &&
            !Windows::UI::ViewManagement::AccessibilitySettings().HighContrast()) {
          const auto alpha = get<Border>(L"WindowTint").Background()
                                 .as<Media::SolidColorBrush>().Color().A;
          if (alpha == 255 || std::none_of(img.pixels.begin(), img.pixels.end(),
              [alpha](auto pixel) { return (pixel >> 24) == alpha; }))
            throw std::runtime_error("No exposed acrylic tint");
        }
        const unsigned paper = theme == ElementTheme::Dark ? 32 : 243;
        for (auto &pixel : img.pixels) {
          const unsigned alpha = pixel >> 24;
          const unsigned behind = (paper * (255 - alpha) + 127) / 255;
          pixel = 0xff000000u | ((pixel & 0xffffffu) + behind * 0x010101u);
        }
        if (std::all_of(img.pixels.begin(), img.pixels.end(),
                        [&](auto c) { return c == img.pixels[0]; }))
          throw std::runtime_error("Empty XAML surface");
        trace(to_string(hstring(stem)) + " " + std::to_string(img.width) + "x" +
              std::to_string(img.height));
        img.bmp(state.dir / (stem + L".bmp"));
      };
      co_await capture(1, 1068, 614, 1, ElementTheme::Light, L"tuner-light");
      editName(true);
      co_await capture(1, 900, 660, 1, ElementTheme::Light, L"tuner-rename");
      editName(false);
      auto saved = state.draft;
      state.draft.set(L"General", L"Shadow", L"2,2,44,000000,35,AAAAAA");
      sync();
      get<CheckBox>(L"DarkPaper").IsChecked(true);
      co_await capture(1, 1000, 815, 1, ElementTheme::Light, L"tuner-shadow");
      get<CheckBox>(L"DarkPaper").IsChecked(false);
      state.draft = saved;
      sync();
      co_await capture(1, 700, 510, 1.25, ElementTheme::Dark, L"tuner-narrow");
      get<TextBox>(L"SampleText")
          .Text(L"YeyeType · 字体微调   مرحبا   \U0001F600");
      co_await capture(1, 960, 680, 2, ElementTheme::Dark, L"tuner-mixed");
      get<TextBox>(L"SampleText").Text(L"");
      api = int(Backend::DirectWrite);
      sync();
      co_await capture(1, 920, 630, 1.5, ElementTheme::Light, L"tuner-dwrite");
      co_await capture(1, 660, 480, 1, ElementTheme::Dark, L"tuner-dwrite-compact");
      co_await capture(1, 1080, 650, 1, ElementTheme::Light, L"tuner-dwrite-wide");
      const auto trackWidth = get<Slider>(L"Gamma").ActualWidth();
      state.draft.set(L"DirectWrite", L"Contrast", L"10");
      state.draft.set(L"DirectWrite", L"ClearTypeLevel", L"0.05");
      sync();
      co_await capture(1, 1080, 650, 1, ElementTheme::Light, L"tuner-dwrite-values");
      for (auto id : {L"Gamma", L"Contrast", L"Level"})
        if (get<Slider>(id).ActualWidth() != trackWidth || trackWidth <= 0)
          throw std::runtime_error("Slider column moved with readout");
      state.draft = saved;
      api = int(Backend::Gdi);
      sync();
      co_await capture(0, 1068, 650, 1, ElementTheme::Light, L"wizard-light");
      co_await capture(0, 716, 570, 1, ElementTheme::Dark, L"wizard-dark");
      co_await capture(2, 840, 590, 1, ElementTheme::Light, L"rules-light");
      co_await capture(3, 720, 560, 1, ElementTheme::Dark, L"settings-dark");
      co_await capture(3, 1140, 610, 1, ElementTheme::Light, L"settings-wide");
      co_await capture(3, 780, 560, 1, ElementTheme::Light, L"settings-light");
      co_await capture(1, 810, 570, 1, ElementTheme::Dark, L"tuner-return");
      // The native brush transition interpolates RGB and alpha independently.
      // A low-alpha white endpoint creates a bright peak even on release.
      if (!Windows::UI::ViewManagement::AccessibilitySettings().HighContrast()) {
        auto steps = get<Grid>(L"SampleSizeSteps");
        winrt::apartment_context uiThread;
        for (auto stateName : {L"PointerOver", L"Pressed", L"Disabled", L"Normal"}) {
          for (auto index : {0u, 2u}) {
            auto button = steps.Children().GetAt(index).as<RepeatButton>();
            if (!VisualStateManager::GoToState(button, stateName, false))
              throw std::runtime_error("Quick adjustment state unavailable");
          }
          co_await winrt::resume_after(std::chrono::milliseconds(120));
          co_await uiThread;
          for (auto index : {0u, 2u}) {
            auto button = steps.Children().GetAt(index);
            auto face = Media::VisualTreeHelper::GetChild(button, 0).as<ContentPresenter>();
            auto fill = face.Background().as<Media::SolidColorBrush>();
            if (fill.Color().A != 255 || fill.Opacity() != 1)
              throw std::runtime_error("Translucent dark quick adjustment fill: " +
                                       to_string(hstring(stateName)));
          }
        }
        trace("Dark quick adjustment state brushes passed");
      }
      switchLanguage(yy::locale::Language::English);
      nav = get<NavigationView>(L"Nav");
      co_await capture(0, 670, 560, 1, ElementTheme::Light, L"wizard-en");
      co_await capture(1, 720, 570, 1, ElementTheme::Dark, L"tuner-en");
      co_await capture(1, 660, 480, 1, ElementTheme::Light, L"tuner-compact");
      co_await capture(2, 720, 570, 1, ElementTheme::Light, L"rules-en");
      switchLanguage(yy::locale::Language::Traditional);
      nav = get<NavigationView>(L"Nav");
      co_await capture(1, 900, 620, 1, ElementTheme::Light, L"tuner-tw");
      co_await capture(0, 660, 540, 1, ElementTheme::Light, L"wizard-tw");
      co_await capture(3, 720, 570, 1, ElementTheme::Light, L"settings-tw");
      if (tabMisaligned) throw std::runtime_error("Top tabs off center");
      trace("Render test passed");
    } catch (std::exception const &e) {
      trace(e.what());
      outcome = 1;
    } catch (...) {
      failure();
    }
    win.Close();
    Exit();
  }
#ifdef YEYETYPE_ACRYLIC_PROBE
  winrt::fire_and_forget liveMaterialTest() {
    auto keepAlive = get_strong();
    try {
      co_await yy::window_test::probe(this);
      trace("Desktop composition test passed");
    } catch (...) {
      failure();
    }
    exiting = true;
    releaseMenu();
    win.Close();
    Exit();
  }
#endif
  // Keep the optical corner adjustment independent of row density.
  // The outer stroke is included in the inset.
  void formMetrics() {
    auto resources = Resources();
    constexpr double radius = 12;
    constexpr double inset = 10;
    const auto stroke = unbox_value<Thickness>(resources.Lookup(box_value(L"ButtonBorderThemeThickness")));
    const auto height = unbox_value<double>(resources.Lookup(box_value(L"TextControlThemeMinHeight")));
    const auto square = unbox_value<double>(resources.Lookup(box_value(L"CheckBoxSize")));
    const double pad = std::max(0., inset - stroke.Left);
    // Align labels with the opposite inset of a standard checkbox row.
    const double labelPad = pad + std::max(0., (height - square) / 2);
    resources.Insert(box_value(L"CardCornerRadius"), box_value(CornerRadius{radius, radius, radius, radius}));
    resources.Insert(box_value(L"FormInset"), box_value(inset));
    resources.Insert(box_value(L"FormControlPadding"), box_value(Thickness{pad, pad, pad, pad}));
    resources.Insert(box_value(L"FormPadding"), box_value(Thickness{labelPad, pad, pad, pad}));
    resources.Insert(box_value(L"FormRowHeight"), box_value(height + 2 * pad));
    resources.Insert(box_value(L"FormLabelMargin"), box_value(Thickness{labelPad, pad, 0, pad}));
    resources.Insert(box_value(L"FormStepMargin"), box_value(Thickness{0, pad, pad, pad}));
    resources.Insert(box_value(L"FormStepDividerMargin"), box_value(Thickness{0, pad + stroke.Top, pad, pad}));
  }
  void OnLaunched(LaunchActivatedEventArgs const &) {
    try {

      trace("Resources");
      Resources().MergedDictionaries().Append(XamlControlsResources());
      formMetrics();
      trace("Window");
      win = Window();
      win.Title(L"YeyeType");
      check_hresult(win.as<IWindowNative>()->get_WindowHandle(&hwnd));
      chrome.initialize(win);
      trace(chrome.hasAcrylic() ? "Desktop Acrylic Thin" : "Solid backdrop fallback");
      std::ifstream f(executable().parent_path() / L"Main.xaml",
                      std::ios::binary);
      std::string x((std::istreambuf_iterator<char>(f)), {});
      trace("XAML");
      xamlSource = str(to_hstring(x));
#ifdef YY_MACTYPE_X64
      connectMac();
#endif
      root = loadView(yy::locale::preferred(state.global));
      trace("Content");
      win.Content(root);
      chrome.attach(win, root, appIcon(32));
      trace("Bind");
      // Launching YeyeType enables global injection by default. Process
      // rules (UnloadDll / ExcludeModule / IncludeModule / AllowOnly) are
      // evaluated by the loader and always take precedence.
#ifndef YY_MACTYPE_X64
      if (!state.flag(L"Enabled", true))
        state.setting(L"Enabled", 1);
#endif
      bind();
      sync();
      if (visualTest) {
        renderTest();
        return;
      }
      if (selfTest && !windowTest) {
        trace("Tabs");
        auto nav = get<NavigationView>(L"Nav");
        for (int i : {1, 2, 3, 0}) {
          nav.SelectedItem(nav.MenuItems().GetAt(i));
          if (i == 2) {
            get<ComboBox>(L"Filter").SelectedIndex(3);
            if (processRows.size() != 72)
              throw std::runtime_error("Rule list incomplete");
            get<TextBox>(L"Search").Text(L"devenv");
            processes(false);
            get<ListView>(L"List").SelectedIndex(0);
            if (processRows.size() != 1 || selectedRule() != Rule::NoSub ||
                !get<Button>(L"Remove").IsEnabled())
              throw std::runtime_error("ExcludeSub selection failed");
            get<TextBox>(L"Search").Text(L"example-missing");
            processes(false);
            if (get<TextBlock>(L"EmptyList").Visibility() !=
                Visibility::Visible)
              throw std::runtime_error("Missing empty state");
            get<TextBox>(L"Search").Text(L"");
            get<ComboBox>(L"Filter").SelectedIndex(0);
          }
          if (i == 1) {
            api = int(Backend::Gdi);
            sync();
            const auto checkpoint = state.history.size();
            const auto draft = state.draft.lines;
            auto mapped = state.draft;
            mapped.set(L"General", tuning::substitutions, L"1");
            tuning::putMapping(mapped, {}, L"Test Family A", L"Arial");
            tuning::putMapping(mapped, {}, L"Test Family B", L"Calibri");
            commitMappings(mapped);
            auto rows = get<StackPanel>(L"MappingRows").Children();
            if (rows.Size() != tuning::mappings(mapped).size() ||
                rows.GetAt(0).as<Grid>().FindName(L"TargetFamily").as<TextBlock>().Text() != L"Calibri")
              throw std::runtime_error("Missing substitution rows");
            state.undo();
            sync();
            get<CheckBox>(L"Shadow").IsChecked(true);
            get<NumberBox>(L"OffsetX").Value(-2);
            get<NumberBox>(L"OffsetY").Value(3);
            get<NumberBox>(L"Opacity").Value(36);
            get<CheckBox>(L"DualShadow").IsChecked(true);
            get<NumberBox>(L"SecondOpacity").Value(52);
            auto verifyShadow = [&] {
              auto pair = yy::font::ShadowPair::parse(
                  state.draft.get(L"General", L"Shadow"));
              if (!pair || !pair->dual || pair->x != -2 || pair->y != 3 ||
                  pair->opacity != 36 || pair->secondOpacity != 52)
                throw std::runtime_error("Dual shadow controls failed");
            };
            verifyShadow();
            get<CheckBox>(L"Shadow").IsChecked(false);
            if (!state.draft.get(L"General", L"Shadow").empty())
              throw std::runtime_error("Disabling shadow failed");
            get<CheckBox>(L"Shadow").IsChecked(true);
            verifyShadow();
            while (state.history.size() > checkpoint)
              state.undo();
            if (draft != state.draft.lines)
              throw std::runtime_error("Shadow undo failed");
            sync();
            trace("Shadow toggle, offsets, dual opacity and undo passed");
            auto weightBox = get<NumberBox>(L"NormalWeight");
            auto prev = weightBox.Value();
            weightBox.Value(prev == 11 ? 12 : 11);
            if (!state.dirty() ||
                state.draft.number(L"General", L"NormalWeight", 100) !=
                    weightBox.Value())
              throw std::runtime_error("Weight draft failed");
            state.undo();
            sync();
            if (weightBox.Value() != prev)
              throw std::runtime_error("Weight undo failed");
            get<ComboBox>(L"AA").SelectedIndex(0);
            if (state.draft.number(L"General", L"AntiAliasMode", -2) != 0 ||
                get<Grid>(L"TextTuningRow").Visibility() !=
                    Visibility::Visible)
              throw std::runtime_error("Grayscale tuning failed");
            state.undo();
            sync();
            api = int(Backend::DirectWrite);
            sync();
            auto level = get<Slider>(L"Level");
            level.Value(level.Value() == 47 ? 40 : 47);
            if (!state.dirty() ||
                std::lround(100 * state.draft.number(L"DirectWrite",
                                                     L"ClearTypeLevel", -1)) !=
                    long(level.Value()))
              throw std::runtime_error("DirectWrite draft failed");
            state.undo();
            auto tabs = get<SelectorBar>(L"Engine");
            auto sizing = get<ComboBox>(L"SampleSize");
            const auto initialSize = sizing.SelectedIndex();
            for (int k : {2, 1, 0}) {
              tabs.SelectedItem(tabs.Items().GetAt(k));
              if (api != k || get<ComboBox>(L"Api").SelectedIndex() != k)
                throw std::runtime_error("Tuner tabs out of sync");
            }
            quick::step(sizing, 1);
            if (sizing.SelectedIndex() != initialSize + 1)
              throw std::runtime_error("Size increment failed");
            sizing.SelectedIndex(0);
            quick::step(sizing, -1);
            if (sizing.SelectedIndex() != 0 || get<Grid>(L"SampleSizeSteps")
                                                   .Children()
                                                   .GetAt(0)
                                                   .as<RepeatButton>()
                                                   .IsEnabled())
              throw std::runtime_error("Lower size bound failed");
            sizing.SelectedIndex(int(yy::preview::sizes.size()) - 1);
            quick::step(sizing, 1);
            if (get<Grid>(L"SampleSizeSteps")
                    .Children()
                    .GetAt(2)
                    .as<RepeatButton>()
                    .IsEnabled() ||
                state.dirty())
              throw std::runtime_error("Upper size bound or draft failed");
            sizing.SelectedIndex(initialSize);
            trace("Tuner tabs and size bounds passed");
            editName(true);
            if (get<TextBox>(L"SaveName").Text() !=
                    state.path().stem().wstring() ||
                get<Button>(L"SaveAs").Visibility() != Visibility::Visible)
              throw std::runtime_error("Profile name editor failed");
            get<TextBox>(L"SaveName").Text(L"invalid:name");
            saveProfile(false);
            if (!editingName)
              throw std::runtime_error("Invalid title accepted");
            editName(false);
            auto contrast = get<Slider>(L"Contrast");
            auto previous = contrast.Value();
            quick::step(contrast, -1);
            if (std::abs(contrast.Value() - previous +
                         contrast.StepFrequency()) > 0.00001)
              throw std::runtime_error("Slider step failed");
            state.undo();
            sync();
            auto normal = get<NumberBox>(L"NormalWeight");
            auto old = normal.Value();
            quick::step(normal, -1);
            if (normal.Value() != old - 1)
              throw std::runtime_error("Number step failed");
            state.undo();
            sync();
            trace("Profile editor, slider and numeric steps passed");
            auto editor = get<TextBox>(L"SampleText");
            editor.Text(L"YeyeType 字形 العربية 123 \U0001f600");
            preview();
            if (!previewGlyphs ||
                get<Controls::Image>(L"BeforeHan").Visibility() !=
                    Visibility::Collapsed)
              throw std::runtime_error("Mixed layout preview failed");
            auto weight = get<Slider>(L"Weight");
            weight.Value(weight.Value() < 2 ? 2.25 : 0.95);
            preview();
            if (!state.dirty() || get<Button>(L"Save").Visibility() != Visibility::Visible)
              throw std::runtime_error("Draft tracking failed");
            state.undo();
            editor.Text(L"");
            sync();
            if (state.dirty() ||
                get<Controls::Image>(L"AfterHan").Visibility() !=
                    Visibility::Visible)
              throw std::runtime_error("Undo or sample reset failed");
          }
        }
        nav.SelectedItem(nav.MenuItems().GetAt(1));
        get<TextBox>(L"SampleText").Text(L"YeyeType live 例");
        get<TextBox>(L"SaveName").Text(L"Draft · 例");
        get<ComboBox>(L"SampleFont").SelectedIndex(2);
        get<ComboBox>(L"SampleSize").SelectedIndex(6);
        get<Slider>(L"Gamma").Value(2.15);
        auto lines = state.draft.lines;
        auto count = state.history.size();
        for (auto lang :
             {yy::locale::Language::English, yy::locale::Language::Traditional,
              yy::locale::Language::Simplified}) {
          switchLanguage(lang);
          nav = get<NavigationView>(L"Nav");
          nav.SelectedItem(nav.MenuItems().GetAt(1));
          if (state.draft.lines != lines || state.history.size() != count ||
              get<TextBox>(L"SampleText").Text() != L"YeyeType live 例" ||
              get<TextBox>(L"SaveName").Text() != L"Draft · 例" ||
              get<ComboBox>(L"SampleFont").SelectedIndex() != 2 ||
              get<ComboBox>(L"SampleSize").SelectedIndex() != 6 ||
              get<ComboBox>(L"Language").SelectedIndex() != int(lang))
            throw std::runtime_error("Language switch lost user edits");
        }
        trace("Three languages retained draft, history and preview");
        for (int scale : {100, 125, 150, 200}) {
          trace("Measure");
          root.Measure({float(120000 / scale), float(90000 / scale)});
          root.Arrange({0, 0, float(120000 / scale), float(90000 / scale)});
        }
        std::ofstream(fs::current_path() / L"selftest.log", std::ios::app)
            << "UI selftest outcome " << outcome << std::endl;
        win.Close();
        Exit();
        return;
      }
      if (!SetWindowSubclass(hwnd, proc, 1, (DWORD_PTR)this))
        throw std::runtime_error("Unable to subscribe to window messages");
      icon.hWnd = hwnd;
      icon.uID = 1;
      icon.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
      icon.uCallbackMessage = WM_APP + 1;
      int dpi = GetDpiForWindow(hwnd);
      icon.hIcon = appIcon(GetSystemMetricsForDpi(SM_CXSMICON, dpi));
      auto large = appIcon(GetSystemMetricsForDpi(SM_CXICON, dpi));
      SendMessageW(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon.hIcon);
      SendMessageW(hwnd, WM_SETICON, ICON_BIG, (LPARAM)large);
      updateTray();
      if (!windowTest)
        addTray();
      else
        get<CheckBox>(L"Startup").IsEnabled(false);
      win.Activate();
#ifdef YEYETYPE_ACRYLIC_PROBE
      if (windowTest)
        liveMaterialTest();
#endif
      if (!state.recoveryCopy.empty())
        note(tr(L"配置已恢复"));
      supervise();
      startup.complete();
    } catch (...) {
      failure();
      Exit();
    }
  }
};
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
  visualTest = wcscmp(args, L"--render-test") == 0;
  windowTest = wcscmp(args, L"--window-test") == 0;
  selfTest = windowTest || visualTest || wcscmp(args, L"--self-test") == 0;
  try {
    // Keep interactive managers from competing over configuration and tray
    // state. The self-tests use an independent directory and no tray icon.
    winrt::handle instance;
    if (!selfTest) {
#ifdef YY_MACTYPE_X64
      showManagerMessage = RegisterWindowMessageW(L"YeyeType.x64.ShowManager.1");
#else
      showManagerMessage = RegisterWindowMessageW(L"YeyeType.ShowManager.1");
#endif
      if (!showManagerMessage)
        throw_last_error();
#ifdef YY_MACTYPE_X64
      HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\YeyeType.x64.Manager.1");
#else
      HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\YeyeType.Manager.1");
#endif
      if (!mutex)
        throw_last_error();
      const bool running = GetLastError() == ERROR_ALREADY_EXISTS;
      instance.attach(mutex);
      if (running) {
        PostMessageW(HWND_BROADCAST, showManagerMessage, 0, 0);
        return 0;
      }
    }
    init_apartment(apartment_type::single_threaded);
    Application::Start([](auto &&) { make<App>(); });
    return outcome;
  } catch (...) {
    failure();
    return 1;
  }
}
