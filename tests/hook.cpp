// SPDX-License-Identifier: GPL-3.0-only
// Loads the real hook DLL into this test process, draws through GDI and
// checks that the FreeType path ran; verifies that DirectWrite/Direct2D
// receive MacType's parameters, antialias mode and grid-fit perturbation
// (Windows keeps rasterizing), and that disabling rendering falls back.
#include "hook_state.hpp"
#include "controller.hpp"
#include "dw_params.hpp"
#include "graphics.hpp"
#include <d2d1.h>
#include <d2d1_1.h>
#include <d2d1helper.h>
#include <d3d11.h>
#include <dxgi.h>
#include <algorithm>
#include <cwchar>
#include <cstring>
#include <functional>
#include <iostream>
#include <vector>
using namespace yy;
#define CHECK(expr)                                                            \
  if (!(expr))                                                                 \
    throw std::runtime_error(#expr)

namespace {
bool wait(const std::function<bool()> &ready, int ms = 6000) {
  for (int i = 0; i < ms / 50; ++i) {
    if (ready())
      return true;
    Sleep(50);
  }
  return false;
}

struct Paint {
  HDC screen = GetDC(nullptr);
  HDC dc = CreateCompatibleDC(screen);
  HBITMAP bitmap{};
  HBITMAP old{};
  void *bits{};
  HFONT font{};
  HFONT oldFont{};
  static constexpr int w = 600, h = 90;
  Paint() {
    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof b;
    b.biWidth = w;
    b.biHeight = -h;
    b.biPlanes = 1;
    b.biBitCount = 32;
    b.biCompression = BI_RGB;
    bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    old = (HBITMAP)SelectObject(dc, bitmap);
    font = CreateFontW(-28, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0,
                       0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    oldFont = (HFONT)SelectObject(dc, font);
  }
  ~Paint() {
    SelectObject(dc, oldFont);
    DeleteObject(font);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
  }
  void draw() {
    RECT bounds{0, 0, w, h};
    FillRect(dc, &bounds, (HBRUSH)GetStockObject(WHITE_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0, 0, 0));
    CHECK(ExtTextOutW(dc, 12, 24, 0, nullptr, L"YeyeType ARM64 rendering", 24,
                      nullptr));
    CHECK(TextOutW(dc, 12, 60, L"MacType compatible", 18));
    GdiFlush();
  }
};

long long countInk(IWICBitmap *bitmap) {
  detail::Com<IWICBitmapLock> lock;
  CHECK(SUCCEEDED(bitmap->Lock(nullptr, WICBitmapLockRead, &lock.p)));
  UINT size = 0;
  BYTE *data = nullptr;
  CHECK(SUCCEEDED(lock->GetDataPointer(&size, &data)));
  long long ink = 0;
  for (UINT i = 0; i + 3 < size; i += 4)
    if (data[i] < 240 || data[i + 1] < 240 || data[i + 2] < 240)
      ++ink;
  return ink;
}

// Explicit glyph run used for analysis and bitmap-target probes.
struct RunFixture {
  detail::Com<IDWriteFontFace> face;
  UINT16 indices[6]{36, 79, 76, 79, 85, 79};
  FLOAT advances[6]{15, 15, 15, 15, 15, 15};
  DWRITE_GLYPH_RUN run{};
  explicit RunFixture(IDWriteFactory *dw) {
    detail::Com<IDWriteGdiInterop> gdi;
    CHECK(SUCCEEDED(dw->GetGdiInterop(&gdi.p)));
    LOGFONTW lf{};
    lf.lfHeight = -24;
    wcscpy_s(lf.lfFaceName, L"Segoe UI");
    detail::Com<IDWriteFont> font;
    CHECK(SUCCEEDED(gdi->CreateFontFromLOGFONT(&lf, &font.p)));
    CHECK(SUCCEEDED(font->CreateFontFace(&face.p)));
    run = {face.p, 24.f, 6, indices, advances, nullptr, FALSE, 0};
  }
};

// Minimal IDWriteTextAnalysisSource for IDWriteFontFallback::MapCharacters.
struct FallbackSource : IDWriteTextAnalysisSource {
  LONG refs = 1;
  std::wstring text;
  std::wstring locale;
  FallbackSource(const wchar_t *t, const wchar_t *loc)
      : text(t), locale(loc ? loc : L"") {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
    if (!out)
      return E_POINTER;
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWriteTextAnalysisSource)) {
      *out = this;
      AddRef();
      return S_OK;
    }
    *out = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override {
    return ULONG(InterlockedIncrement(&refs));
  }
  ULONG STDMETHODCALLTYPE Release() override {
    const LONG left = InterlockedDecrement(&refs);
    if (!left)
      delete this;
    return ULONG(left);
  }
  HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 pos, WCHAR const **s,
                                              UINT32 *n) override {
    if (pos >= text.size()) {
      *s = nullptr;
      *n = 0;
      return S_OK;
    }
    *s = text.c_str() + pos;
    *n = UINT32(text.size() - pos);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 pos, WCHAR const **s,
                                                  UINT32 *n) override {
    if (!pos || pos > text.size()) {
      *s = nullptr;
      *n = 0;
      return S_OK;
    }
    *s = text.c_str();
    *n = pos;
    return S_OK;
  }
  DWRITE_READING_DIRECTION STDMETHODCALLTYPE
  GetParagraphReadingDirection() override {
    return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT;
  }
  HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32, UINT32 *n,
                                          WCHAR const **loc) override {
    *n = UINT32(locale.size());
    *loc = locale.empty() ? L"" : locale.c_str();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE
  GetNumberSubstitution(UINT32, UINT32 *n,
                        IDWriteNumberSubstitution **ns) override {
    *n = 0;
    *ns = nullptr;
    return S_OK;
  }
};

std::wstring familyNameOfFont(IDWriteFont *font) {
  if (!font)
    return L"";
  detail::Com<IDWriteFontFamily> family;
  if (FAILED(font->GetFontFamily(&family.p)) || !family.p)
    return L"";
  detail::Com<IDWriteLocalizedStrings> names;
  if (FAILED(family->GetFamilyNames(&names.p)) || !names.p)
    return L"";
  UINT32 index = 0;
  BOOL exists = FALSE;
  names->FindLocaleName(L"en-us", &index, &exists);
  if (!exists)
    index = 0;
  wchar_t buffer[160]{};
  if (FAILED(names->GetString(index, buffer, 160)))
    return L"";
  return buffer;
}

std::wstring familyNameOfFace(IDWriteFontFace *face) {
  if (!face)
    return L"";
  detail::Com<IDWriteFontFace3> face3;
  if (FAILED(face->QueryInterface(IID_PPV_ARGS(&face3.p))) || !face3.p)
    return L"";
  detail::Com<IDWriteLocalizedStrings> names;
  if (FAILED(face3->GetFamilyNames(&names.p)) || !names.p)
    return L"";
  UINT32 index = 0;
  BOOL exists = FALSE;
  names->FindLocaleName(L"en-us", &index, &exists);
  if (!exists)
    index = 0;
  wchar_t buffer[160]{};
  if (FAILED(names->GetString(index, buffer, 160)))
    return L"";
  return buffer;
}

struct LegacyMap {
  HRESULT hr = E_FAIL;
  UINT32 mapped = 0;
  FLOAT scale = 1.f;
  std::wstring family;
  DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
  DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
  DWRITE_FONT_SIMULATIONS simulations = DWRITE_FONT_SIMULATIONS_NONE;
};

LegacyMap mapLegacy(IDWriteFontFallback *fallback, const wchar_t *text,
                    UINT32 pos, UINT32 len, const wchar_t *base,
                    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL,
                    DWRITE_FONT_STRETCH stretch = DWRITE_FONT_STRETCH_NORMAL,
                    const wchar_t *locale = L"zh-cn") {
  auto *source = new FallbackSource(text, locale);
  detail::Com<IDWriteFont> font;
  LegacyMap out;
  out.hr = fallback->MapCharacters(source, pos, len, nullptr, base, weight,
                                   style, stretch, &out.mapped, &font.p,
                                   &out.scale);
  out.family = familyNameOfFont(font.p);
  if (font.p) {
    out.weight = font->GetWeight();
    out.style = font->GetStyle();
    out.simulations = font->GetSimulations();
  }
  source->Release();
  return out;
}

struct V1Map {
  HRESULT hr = E_FAIL;
  UINT32 mapped = 0;
  FLOAT scale = 1.f;
  std::wstring family;
  DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
  DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL;
  DWRITE_FONT_SIMULATIONS simulations = DWRITE_FONT_SIMULATIONS_NONE;
};

V1Map mapV1(IDWriteFontFallback1 *fallback, const wchar_t *text, UINT32 pos,
            UINT32 len, const wchar_t *base,
            const DWRITE_FONT_AXIS_VALUE *axes = nullptr, UINT32 axisCount = 0,
            const wchar_t *locale = L"zh-cn") {
  auto *source = new FallbackSource(text, locale);
  detail::Com<IDWriteFontFace5> face;
  V1Map out;
  out.hr = fallback->MapCharacters(source, pos, len, nullptr, base, axes,
                                   axisCount, &out.mapped, &out.scale,
                                   &face.p);
  out.family = familyNameOfFace(face.p);
  if (face.p) {
    out.simulations = face->GetSimulations();
    detail::Com<IDWriteFontFace3> face3;
    if (SUCCEEDED(face->QueryInterface(IID_PPV_ARGS(&face3.p))) && face3.p) {
      out.weight = face3->GetWeight();
      out.style = face3->GetStyle();
    }
  }
  source->Release();
  return out;
}
} // namespace

int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 3);
  const fs::path seed = argv[1], dll = argv[2];
  auto root = fs::current_path() /
              (L"test-hook-" + std::to_wstring(GetCurrentProcessId()));
  auto home = root / L"YeyeType";
  fs::create_directories(home / L"ini");
  fs::copy_file(seed / L"MacType.ini", home / L"MacType.ini",
                fs::copy_options::overwrite_existing);
  fs::copy_file(seed / L"ini" / L"Default.ini", home / L"ini" / L"Default.ini",
                fs::copy_options::overwrite_existing);
  auto config = Ini::read(home / L"MacType.ini");
  config.set(L"YeyeType", L"Enabled", L"1");
  config.save(home / L"MacType.ini");
  // Deterministic parameters for the isolated profile: grayscale AA makes the
  // forced D2D antialias mode distinguishable from the native default.
  auto profile = Ini::read(home / L"ini" / L"Default.ini");
  profile.set(L"General", L"AntiAliasMode", L"0");
  profile.set(L"General", L"HintingMode", L"1");
  profile.set(L"DirectWrite", L"RenderingMode", L"6");
  profile.set(L"DirectWrite", L"GammaValue", L"1.5");
  profile.set(L"DirectWrite", L"Contrast", L"1.25");
  profile.set(L"DirectWrite", L"ClearTypeLevel", L"0.75");
  // Start with the custom CJK fallback disabled; the fallback block below
  // enables it through a live profile edit.
  profile.set(L"DirectWrite", L"FallbackCJK", L"");
  // Font substitution for the MacType-compatible font hooks.
  LOGFONTW syslf{};
  HGDIOBJ rawGui = GetStockObject(DEFAULT_GUI_FONT);
  const bool haveSysFace =
      rawGui && GetObjectW(rawGui, sizeof syslf, &syslf) &&
      syslf.lfFaceName[0];
  const wchar_t *guiTarget =
      haveSysFace && _wcsicmp(syslf.lfFaceName, L"Arial") == 0
          ? L"Times New Roman"
          : L"Arial";
  if (haveSysFace)
    profile.set(L"FontSubstitutes", syslf.lfFaceName, guiTarget);
  profile.set(L"FontSubstitutes", L"Segoe UI", L"Arial");
  profile.set(L"General", L"FontSubstitutes", L"1");
  profile.set(L"General", L"ForceChangeFont", L"");
  profile.save(home / L"ini" / L"Default.ini");
  const auto expected = yy::dw::read(profile);
  CHECK(SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()) != 0);

  CHECK(LoadLibraryW(dll.c_str()));
  inject::StateView view;
  CHECK(wait([&] {
    view = inject::StateView::open(GetCurrentProcessId());
    return view.valid();
  }));
  if (!wait([&] { return view.data->active == 1; })) {
    std::wcerr << L"hook not active: installed=" << view.data->installed
               << L" verdict=" << view.data->verdict
               << L" generation=" << view.data->generation << L"\n";
    throw std::runtime_error("hook did not activate");
  }
  std::wcout << L"hook installed, generation " << view.data->generation
             << L", " << view.data->profile << L"\n";
  {
    Paint paint;
    const auto before = view.data->glyphs;
    paint.draw();
    CHECK(wait([&] { return view.data->glyphs > before; }, 2000));
    std::wcout << L"FreeType glyphs drawn: " << view.data->glyphs - before
               << L"\n";

    // ANSI entry points convert to Unicode and use the same FreeType path.
    const auto beforeAnsi = view.data->glyphs;
    CHECK(ExtTextOutA(paint.dc, 12, 38, 0, nullptr, "ANSI ExtTextOutA", 16,
                      nullptr));
    CHECK(TextOutA(paint.dc, 12, 48, "ANSI TextOutA", 13));
    CHECK(wait([&] { return view.data->glyphs > beforeAnsi; }, 2000));
    std::wcout << L"ANSI FreeType glyphs: " << view.data->glyphs - beforeAnsi
               << L"\n";

    // Font substitution is hidden from callers: GetObjectW / GetTextFaceW
    // report the requested face, GetFontData still exposes the name table.
    const auto beforeSub = view.data->glyphs;
    paint.draw();
    CHECK(wait([&] { return view.data->glyphs > beforeSub; }, 2000));
    LOGFONTW gotLf{};
    CHECK(GetObjectW(paint.font, sizeof gotLf, &gotLf) == sizeof(LOGFONTW));
    CHECK(_wcsicmp(gotLf.lfFaceName, L"Segoe UI") == 0);
    wchar_t faceName[LF_FACESIZE]{};
    CHECK(GetTextFaceW(paint.dc, LF_FACESIZE, faceName) > 0);
    std::wcout << L"GetTextFaceW: " << faceName << L"\n";
    CHECK(_wcsicmp(faceName, L"Segoe UI") == 0);
    CHECK(GetFontData(paint.dc, 0x656d616e, 0, nullptr, 0) != GDI_ERROR);
    // DEFAULT_GUI_FONT returns the substituted stand-in and stays alive.
    if (haveSysFace) {
      HGDIOBJ hookedGui = GetStockObject(DEFAULT_GUI_FONT);
      CHECK(hookedGui && hookedGui != rawGui);
      CHECK(GetObjectType(hookedGui) == OBJ_FONT);
      LOGFONTW guiLf{};
      CHECK(GetObjectW(hookedGui, sizeof guiLf, &guiLf) == sizeof(LOGFONTW));
      CHECK(_wcsicmp(guiLf.lfFaceName, guiTarget) == 0);
      CHECK(DeleteObject(hookedGui));
      CHECK(GetStockObject(DEFAULT_GUI_FONT) == hookedGui);
    }
    // BeginPath/EndPath: GDI records glyph outlines; FreeType stays out.
    const auto beforePath = view.data->glyphs;
    CHECK(BeginPath(paint.dc));
    CHECK(ExtTextOutW(paint.dc, 20, 70, 0, nullptr, L"path text", 9, nullptr));
    CHECK(EndPath(paint.dc));
    CHECK(view.data->glyphs == beforePath);
    const auto beforeAfterPath = view.data->glyphs;
    CHECK(ExtTextOutW(paint.dc, 20, 80, 0, nullptr, L"after path", 10,
                      nullptr));
    CHECK(view.data->glyphs > beforeAfterPath);
    // Removing a font resource invalidates cached FreeType faces safely.
    CHECK(!RemoveFontResourceExW(L"YeyeType-missing-font.ttf", 0, nullptr));

    // user32 DrawTextW bypasses gdi32!ExtTextOutW on ARM64: it either reaches
    // the kernel through win32u!NtGdiExtTextOutW directly (memory DCs) or
    // hands glyph runs to GDI batching (window DCs). Both routes must still
    // end in the FreeType renderer.
    const auto beforeDraw = view.data->glyphs;
    RECT drawRect{8, 8, 400, 70};
    CHECK(DrawTextW(paint.dc, L"DrawTextW FreeType run", -1, &drawRect,
                    DT_LEFT | DT_TOP) > 0);
    CHECK(view.data->glyphs > beforeDraw);
    std::wcout << L"DrawTextW FreeType glyphs: " << view.data->glyphs - beforeDraw
               << L"\n";

    // Uniscribe emits ETO_GLYPH_INDEX runs; glyph indices are rendered
    // directly without going through GetGlyphIndicesW.
    const auto beforeIndexed = view.data->glyphs;
    WORD glyphIds[4]{};
    CHECK(GetGlyphIndicesW(paint.dc, L"ABCD", 4, glyphIds, 0) == 4);
    const int advances[4]{12, 12, 12, 12};
    CHECK(ExtTextOutW(paint.dc, 8, 80, ETO_GLYPH_INDEX, nullptr,
                      reinterpret_cast<LPCWSTR>(glyphIds), 4, advances));
    CHECK(view.data->glyphs > beforeIndexed);
    std::wcout << L"ETO_GLYPH_INDEX FreeType glyphs: "
               << view.data->glyphs - beforeIndexed << L"\n";

    // DirectUI shell views (the Windows 11 File Explorer file list) draw on
    // a GM_ADVANCED DC whose world transform translates an item-local surface
    // and emit glyph-index runs; FreeType must handle that and map the run to
    // device pixels exactly once.
    CHECK(SetGraphicsMode(paint.dc, GM_ADVANCED) != 0);
    const auto beforeAdvanced = view.data->glyphs;
    CHECK(ExtTextOutW(paint.dc, 180, 80, ETO_GLYPH_INDEX, nullptr,
                      reinterpret_cast<LPCWSTR>(glyphIds), 4, advances));
    CHECK(view.data->glyphs > beforeAdvanced);
    std::wcout << L"GM_ADVANCED identity glyphs: "
               << view.data->glyphs - beforeAdvanced << L"\n";

    std::memset(paint.bits, 0xff, size_t(Paint::w) * Paint::h * 4);
    GdiFlush();
    XFORM translated{1.f, 0.f, 0.f, 1.f, 100.f, 0.f};
    CHECK(SetWorldTransform(paint.dc, &translated));
    const auto beforeTranslated = view.data->glyphs;
    CHECK(ExtTextOutW(paint.dc, 8, 80, ETO_GLYPH_INDEX, nullptr,
                      reinterpret_cast<LPCWSTR>(glyphIds), 4, advances));
    CHECK(view.data->glyphs > beforeTranslated);
    GdiFlush();
    {
      const auto *pixels = static_cast<const unsigned *>(paint.bits);
      bool leftInk = false, rightInk = false;
      for (int yy = 0; yy < Paint::h; ++yy)
        for (int xx = 0; xx < Paint::w; ++xx) {
          const unsigned p = pixels[size_t(yy) * Paint::w + xx];
          if ((p & 0xffu) >= 240 && ((p >> 8) & 0xffu) >= 240 &&
              ((p >> 16) & 0xffu) >= 240)
            continue;
          (xx < 100 ? leftInk : rightInk) = true;
        }
      CHECK(!leftInk);
      CHECK(rightInk);
    }
    std::wcout << L"GM_ADVANCED translated glyphs: "
               << view.data->glyphs - beforeTranslated << L"\n";
    // Scaled or rotated transforms are not representable by the device-pixel
    // FreeType path; the run must fall back to GDI instead of misplacing ink.
    XFORM scaled{2.f, 0.f, 0.f, 2.f, 0.f, 0.f};
    CHECK(SetWorldTransform(paint.dc, &scaled));
    const auto beforeScaled = view.data->glyphs;
    CHECK(ExtTextOutW(paint.dc, 8, 100, ETO_GLYPH_INDEX, nullptr,
                      reinterpret_cast<LPCWSTR>(glyphIds), 4, advances));
    CHECK(view.data->glyphs == beforeScaled);
    XFORM identity{1.f, 0.f, 0.f, 1.f, 0.f, 0.f};
    CHECK(SetWorldTransform(paint.dc, &identity));
    CHECK(SetGraphicsMode(paint.dc, GM_COMPATIBLE) != 0);
  }

  // Opaque background fills on 32-bit DIB surfaces must not invent an alpha
  // channel: GDI leaves alpha untouched, and Windows 11 desktop icon labels
  // are composited from transparent DIBs. Writing 0xFF alpha turned every
  // label cell into an opaque black box.
  {
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof b;
    b.biWidth = 240;
    b.biHeight = -60;
    b.biPlanes = 1;
    b.biBitCount = 32;
    b.biCompression = BI_RGB;
    void *bits = nullptr;
    HBITMAP dib =
        CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    CHECK(dib && bits);
    HGDIOBJ oldBitmap = SelectObject(dc, dib);
    std::memset(bits, 0, size_t(240) * 60 * 4);
    HFONT font = CreateFontW(-24, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                             DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                             L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, OPAQUE);
    SetBkColor(dc, RGB(0, 0, 0));
    SetTextColor(dc, RGB(255, 255, 255));
    const auto beforeOpaque = view.data->glyphs;
    CHECK(ExtTextOutW(dc, 8, 8, 0, nullptr, L"Desktop label", 13, nullptr));
    GdiFlush();
    CHECK(view.data->glyphs > beforeOpaque);
    const auto *px = static_cast<const unsigned *>(bits);
    bool ink = false, opaque = false;
    for (int i = 0; i < 240 * 60; ++i) {
      if (px[i] & 0xff000000u)
        opaque = true;
      if ((px[i] & 0x00ffffffu) > 0x00202020u)
        ink = true;
    }
    CHECK(ink);
    CHECK(!opaque);
    std::wcout << L"DIB opaque alpha preserved glyphs: "
               << view.data->glyphs - beforeOpaque << L"\n";
    SelectObject(dc, oldFont);
    DeleteObject(font);
    SelectObject(dc, oldBitmap);
    DeleteObject(dib);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
  }

  // Window DCs use GDI's batching path for text; the run must be rendered
  // before the batch is queued, which the exported-API detours guarantee.
  {
    struct WindowProbe {
      HFONT font{};
      bool painted = false;
      static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto *self = reinterpret_cast<WindowProbe *>(
            GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_PAINT && self && self->font) {
          PAINTSTRUCT ps{};
          HDC dc = BeginPaint(hwnd, &ps);
          HGDIOBJ old = SelectObject(dc, self->font);
          SetBkMode(dc, TRANSPARENT);
          SetTextColor(dc, RGB(0, 0, 0));
          RECT r{0, 0, 320, 64};
          FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
          ExtTextOutW(dc, 10, 28, 0, nullptr, L"window dc run", 13, nullptr);
          SelectObject(dc, old);
          self->painted = true;
          EndPaint(hwnd, &ps);
          return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
      }
    };
    WindowProbe probe;
    probe.font = CreateFontW(-24, 0, 0, 0, FW_NORMAL, 0, 0, 0,
                             DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                             L"Segoe UI");
    WNDCLASSW wc{};
    wc.lpfnWndProc = WindowProbe::proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"YeyeHookTestWnd";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"probe",
                                  WS_POPUP | WS_VISIBLE, 20, 20, 320, 64,
                                  nullptr, nullptr, wc.hInstance, nullptr);
    CHECK(window != nullptr);
    SetWindowLongPtrW(window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(&probe));
    const auto beforeWindow = view.data->glyphs;
    UpdateWindow(window);
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    DestroyWindow(window);
    DeleteObject(probe.font);
    CHECK(probe.painted);
    CHECK(view.data->glyphs > beforeWindow);
    std::wcout << L"window DC FreeType glyphs: "
               << view.data->glyphs - beforeWindow << L"\n";
  }

  // DirectWrite: parameters go to IDWriteGlyphRunAnalysis::GetAlphaBlendParams
  // and IDWriteBitmapRenderTarget::DrawGlyphRun; Windows rasterizes the glyphs.
  {
    detail::Com<IDWriteFactory> dw;
    CHECK(SUCCEEDED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&dw.p))));
    CHECK(view.data->dwrite == 1 && view.data->dwSlots >= 3);
    detail::Com<IDWriteRenderingParams> native;
    CHECK(SUCCEEDED(dw->CreateRenderingParams(&native.p)));
    RunFixture fixture(dw.p);
    detail::Com<IDWriteFactory2> dw2;
    CHECK(SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&dw2.p))));
    const auto perturbBefore = view.data->dwPerturb;
    detail::Com<IDWriteGlyphRunAnalysis> analysis;
    CHECK(SUCCEEDED(dw2->CreateGlyphRunAnalysis(
        &fixture.run, nullptr, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
        DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_DEFAULT,
        DWRITE_TEXT_ANTIALIAS_MODE_CLEARTYPE, 20.f, 40.f, &analysis.p)));
    RECT box{};
    CHECK(SUCCEEDED(analysis->GetAlphaTextureBounds(
        DWRITE_TEXTURE_CLEARTYPE_3x1, &box)));
    std::vector<BYTE> alpha(size_t(box.right - box.left) *
                                (box.bottom - box.top) * 3,
                            0);
    CHECK(SUCCEEDED(analysis->CreateAlphaTexture(
        DWRITE_TEXTURE_CLEARTYPE_3x1, &box, alpha.data(),
        UINT32(alpha.size()))));
    const auto nonzero =
        std::count_if(alpha.begin(), alpha.end(), [](BYTE b) { return b; });
    CHECK(nonzero > 10);
    FLOAT gamma = 0, contrast = 0, level = 0;
    CHECK(SUCCEEDED(analysis->GetAlphaBlendParams(
        native.p, &gamma, &contrast, &level)));
    std::wcout << L"dw blend: gamma=" << gamma << L" contrast=" << contrast
               << L" level=" << level << L" expected gamma="
               << expected.gamma << L" contrast=" << expected.contrast
               << L" mode=" << int(expected.mode) << L" runs="
               << view.data->dwRuns2 << L" params=" << view.data->params
               << L" dwPerturb=" << view.data->dwPerturb - perturbBefore
               << L"\n";
    CHECK(std::abs(gamma - expected.gamma) < 0.02f);
    CHECK(std::abs(contrast - expected.contrast) < 0.05f);
    CHECK(view.data->dwRuns2 > 0 && view.data->params > 0);

    // Bitmap render target (IDWriteGdiInterop) path.
    detail::Com<IDWriteGdiInterop> gdi;
    CHECK(SUCCEEDED(dw->GetGdiInterop(&gdi.p)));
    // DWrite font substitution (CreateFontFace hook): a Segoe UI face is
    // rebuilt from the mapped Arial LOGFONT.
    {
      LOGFONTW lf{};
      lf.lfHeight = -24;
      wcscpy_s(lf.lfFaceName, L"Segoe UI");
      detail::Com<IDWriteFont> dfont;
      CHECK(SUCCEEDED(gdi->CreateFontFromLOGFONT(&lf, &dfont.p)));
      detail::Com<IDWriteFontFace> dface;
      CHECK(SUCCEEDED(dfont->CreateFontFace(&dface.p)));
      LOGFONTW converted{};
      CHECK(SUCCEEDED(
          gdi->ConvertFontFaceToLOGFONT(dface.p, &converted)));
      std::wcout << L"DWrite font face: " << converted.lfFaceName << L"\n";
      CHECK(_wcsicmp(converted.lfFaceName, L"Arial") == 0);
    }
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, 200, 60);
    HBITMAP old = (HBITMAP)SelectObject(dc, bmp);
    detail::Com<IDWriteBitmapRenderTarget> target;
    CHECK(SUCCEEDED(gdi->CreateBitmapRenderTarget(dc, 200, 60, &target.p)));
    RECT black{};
    const auto paramsBefore = view.data->params;
    const auto bitmapPerturb = view.data->dwPerturb;
    CHECK(SUCCEEDED(target->DrawGlyphRun(10.f, 30.f,
                                         DWRITE_MEASURING_MODE_NATURAL,
                                         &fixture.run, nullptr, RGB(0, 0, 0),
                                         &black)));
    std::wcout << L"bitmap target: params+=" << view.data->params - paramsBefore
               << L" dwPerturb+=" << view.data->dwPerturb - bitmapPerturb
               << L"\n";
    CHECK(view.data->params > paramsBefore);
    CHECK(view.data->dwPerturb > bitmapPerturb);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
  }

  // Direct2D 1.0 (WIC render target): new targets get the configured AA mode
  // and rendering params; DrawTextLayout/DrawGlyphRun perturb the transform.
  {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    detail::Com<IWICImagingFactory> wic;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                     CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&wic.p))));
    detail::Com<IWICBitmap> bitmap;
    CHECK(SUCCEEDED(wic->CreateBitmap(600, 90, GUID_WICPixelFormat32bppPBGRA,
                                      WICBitmapCacheOnLoad, &bitmap.p)));
    detail::Com<ID2D1Factory> d2;
    CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                      __uuidof(ID2D1Factory), nullptr,
                                      reinterpret_cast<void **>(&d2.p))));
    detail::Com<ID2D1RenderTarget> rt;
    CHECK(SUCCEEDED(d2->CreateWicBitmapRenderTarget(
        bitmap.p, D2D1::RenderTargetProperties(), &rt.p)));
    CHECK(rt->GetTextAntialiasMode() == D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    detail::Com<IDWriteRenderingParams> trp;
    rt->GetTextRenderingParams(&trp.p);
    CHECK(trp.p != nullptr);
    CHECK(std::abs(trp->GetGamma() - expected.gamma) < 0.02f);
    CHECK(std::abs(trp->GetEnhancedContrast() - expected.contrast) < 0.05f);
    CHECK(std::abs(trp->GetClearTypeLevel() - expected.level) < 0.05f);
    detail::Com<IDWriteFactory> dw;
    CHECK(SUCCEEDED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&dw.p))));
    detail::Com<IDWriteTextFormat> fmt;
    CHECK(SUCCEEDED(dw->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 24.f, L"en-US",
        &fmt.p)));
    const auto text = L"YeyeType DirectWrite rasterization";
    detail::Com<IDWriteTextLayout> layout;
    CHECK(SUCCEEDED(dw->CreateTextLayout(text, UINT32(wcslen(text)), fmt.p,
                                         580.f, 80.f, &layout.p)));
    detail::Com<ID2D1SolidColorBrush> brush;
    CHECK(SUCCEEDED(
        rt->CreateSolidColorBrush(D2D1::ColorF(0.f, 0.f, 0.f), &brush.p)));
    const auto callsBefore = view.data->d2dCalls;
    const auto d2dPerturbBefore = view.data->d2dPerturb;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(1.f, 1.f, 1.f));
    rt->DrawTextLayout(D2D1::Point2F(8.f, 8.f), layout.p, brush.p);
    CHECK(SUCCEEDED(rt->EndDraw()));
    CHECK(view.data->d2dCalls > callsBefore);
    CHECK(view.data->d2dPerturb > d2dPerturbBefore);
    CHECK(countInk(bitmap.p) > 100);
    std::wcout << L"D2D target: aa=" << int(rt->GetTextAntialiasMode())
               << L" gamma=" << trp->GetGamma()
               << L" calls+=" << view.data->d2dCalls - callsBefore
               << L" perturb+="
               << view.data->d2dPerturb - d2dPerturbBefore << L" ink="
               << countInk(bitmap.p) << L"\n";

    // Explicit DrawGlyphRun must be perturbed as well.
    RunFixture fixture(dw.p);
    const auto runPerturb = view.data->d2dPerturb;
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(1.f, 1.f, 1.f));
    rt->DrawGlyphRun(D2D1::Point2F(8.f, 30.f), &fixture.run, brush.p,
                     DWRITE_MEASURING_MODE_NATURAL);
    CHECK(SUCCEEDED(rt->EndDraw()));
    CHECK(view.data->d2dPerturb > runPerturb);
  }

  // Direct2D 1.1 device context (WinUI/XAML path): same parameter and
  // perturbation treatment, Windows still rasterizes.
  {
    detail::Com<IDWriteFactory> dw;
    CHECK(SUCCEEDED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&dw.p))));
    using CreateD3D = HRESULT(WINAPI *)(IDXGIAdapter *, D3D_DRIVER_TYPE,
                                        HMODULE, UINT,
                                        const D3D_FEATURE_LEVEL *, UINT, UINT,
                                        ID3D11Device **, D3D_FEATURE_LEVEL *,
                                        ID3D11DeviceContext **);
    auto mod = LoadLibraryW(L"d3d11.dll");
    auto create = mod ? reinterpret_cast<CreateD3D>(
                            GetProcAddress(mod, "D3D11CreateDevice"))
                      : nullptr;
    CHECK(create);
    detail::Com<ID3D11Device> d3d;
    detail::Com<ID3D11DeviceContext> d3dContext;
    CHECK(SUCCEEDED(create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                           D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, &d3d.p, nullptr,
                           &d3dContext.p)));
    detail::Com<IDXGIDevice> dxgi;
    CHECK(SUCCEEDED(d3d->QueryInterface(IID_PPV_ARGS(&dxgi.p))));
    detail::Com<ID2D1Factory1> f1;
    CHECK(SUCCEEDED(D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), nullptr,
        reinterpret_cast<void **>(&f1.p))));
    detail::Com<ID2D1Device> device;
    CHECK(SUCCEEDED(f1->CreateDevice(dxgi.p, &device.p)));
    detail::Com<ID2D1DeviceContext> ctx;
    CHECK(SUCCEEDED(device->CreateDeviceContext(
        D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &ctx.p)));
    CHECK(ctx->GetTextAntialiasMode() == D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    detail::Com<IDWriteRenderingParams> trp;
    ctx->GetTextRenderingParams(&trp.p);
    CHECK(trp.p != nullptr);
    CHECK(std::abs(trp->GetGamma() - expected.gamma) < 0.02f);
    auto bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    detail::Com<ID2D1Bitmap1> surface;
    CHECK(SUCCEEDED(ctx->CreateBitmap(D2D1::SizeU(600, 90), nullptr, 0, bp,
                                     &surface.p)));
    ctx->SetTarget(surface.p);
    detail::Com<ID2D1SolidColorBrush> solid;
    CHECK(SUCCEEDED(ctx->CreateSolidColorBrush(
        D2D1::ColorF(0.f, 0.f, 0.f), &solid.p)));
    detail::Com<IDWriteTextFormat> fmt;
    CHECK(SUCCEEDED(dw->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 24.f, L"en-US",
        &fmt.p)));
    const auto sample = L"WinUI device context text";
    detail::Com<IDWriteTextLayout> layout;
    CHECK(SUCCEEDED(dw->CreateTextLayout(sample, UINT32(wcslen(sample)),
                                        fmt.p, 580.f, 80.f, &layout.p)));
    const auto callsBefore = view.data->d2dCalls;
    const auto perturbBefore = view.data->d2dPerturb;
    ctx->BeginDraw();
    ctx->Clear(D2D1::ColorF(1.f, 1.f, 1.f));
    ctx->DrawTextLayout(D2D1::Point2F(8.f, 8.f), layout.p, solid.p);
    auto hr = ctx->EndDraw();
    std::wcout << L"device context: hr=" << std::hex << (long)hr << std::dec
               << L" calls+=" << view.data->d2dCalls - callsBefore
               << L" perturb+=" << view.data->d2dPerturb - perturbBefore
               << L"\n";
    CHECK(SUCCEEDED(hr));
    CHECK(view.data->d2dCalls > callsBefore);
    CHECK(view.data->d2dPerturb > perturbBefore);

    // D2D1CreateDevice export hook propagates to the new device and context.
    using CreateDeviceExport = HRESULT(WINAPI *)(
        IDXGIDevice *, const D2D1_CREATION_PROPERTIES *, ID2D1Device **);
    auto d2mod = GetModuleHandleW(L"d2d1.dll");
    auto createDevice = d2mod ? reinterpret_cast<CreateDeviceExport>(
                                    GetProcAddress(d2mod, "D2D1CreateDevice"))
                              : nullptr;
    if (createDevice) {
      detail::Com<ID2D1Device> device2;
      CHECK(SUCCEEDED(createDevice(dxgi.p, nullptr, &device2.p)));
      detail::Com<ID2D1DeviceContext> ctx2;
      CHECK(SUCCEEDED(device2->CreateDeviceContext(
          D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &ctx2.p)));
      CHECK(ctx2->GetTextAntialiasMode() == D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
      detail::Com<IDWriteRenderingParams> trp2;
      ctx2->GetTextRenderingParams(&trp2.p);
      CHECK(trp2.p != nullptr);
      CHECK(std::abs(trp2->GetGamma() - expected.gamma) < 0.02f);
      std::wcout << L"D2D export device context: gamma=" << trp2->GetGamma()
                 << L"\n";
    }
  }

  // DirectWrite custom CJK fallback. [DirectWrite] FallbackCJK routes missing
  // Han, CJK punctuation and fullwidth characters to the configured family;
  // base-font coverage is preserved and kana, Hangul, emoji and glyphs the
  // target family lacks fall through to the native fallback. Both
  // MapCharacters signatures must agree.
  {
    detail::Com<IDWriteFactory> dw;
    CHECK(SUCCEEDED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&dw.p))));
    detail::Com<IDWriteFactory2> dw2;
    CHECK(SUCCEEDED(dw->QueryInterface(IID_PPV_ARGS(&dw2.p))));
    detail::Com<IDWriteFontFallback> fallback;
    CHECK(SUCCEEDED(dw2->GetSystemFontFallback(&fallback.p)));
    detail::Com<IDWriteFontFallback1> fallback1;
    CHECK(SUCCEEDED(
        fallback->QueryInterface(IID_PPV_ARGS(&fallback1.p))));
    detail::Com<IDWriteFontCollection> fonts;
    CHECK(SUCCEEDED(dw->GetSystemFontCollection(&fonts.p, FALSE)));
    UINT32 sarasaIndex = 0;
    BOOL hasSarasa = FALSE;
    CHECK(SUCCEEDED(fonts->FindFamilyName(L"Sarasa UI TC", &sarasaIndex,
                                          &hasSarasa)));
    const wchar_t *cjkText = L"\u4E2D\u6587\u6D4B\u8BD5";
    // With no FallbackCJK the wrapper must leave native behavior untouched.
    const auto baseline =
        mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI");
    CHECK(SUCCEEDED(baseline.hr) && baseline.mapped > 0);
    CHECK(baseline.family != L"Sarasa UI TC");
    std::wcout << L"dw fallback disabled: mapped=" << baseline.mapped
               << L" family=" << baseline.family << L"\n";

    // Native IDWriteFontFallbackBuilder::AddMappings reads implementation
    // fields of the fallback it is given; the wrapper returned by
    // GetSystemFontFallback must be unwrapped before that call.
    {
      detail::Com<IDWriteFontFallbackBuilder> builder;
      CHECK(SUCCEEDED(dw2->CreateFontFallbackBuilder(&builder.p)));
      CHECK(SUCCEEDED(builder->AddMappings(fallback.p)));
      if (hasSarasa) {
        const DWRITE_UNICODE_RANGE range{0x4E00, 0x9FFF};
        const wchar_t *targets[] = {L"Sarasa UI TC"};
        CHECK(SUCCEEDED(builder->AddMapping(&range, 1, targets, 1)));
      }
      detail::Com<IDWriteFontFallback> built;
      CHECK(SUCCEEDED(builder->CreateFontFallback(&built.p)));
      auto mapped = mapLegacy(built.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(SUCCEEDED(mapped.hr) && mapped.mapped > 0 &&
            !mapped.family.empty());
      std::wcout << L"dw fallback builder AddMappings: family="
                 << mapped.family << L"\n";
    }

    const wchar_t *mixed = L"Hello \u4E2D\u6587\u6D4B\u8BD5 "
                           L"\u65E5\u672C\u8A9E \uD55C\uAD6D\uC5B4 "
                           L"\U0001F600 \uFF21\uFF11\uFF0C\u3002";
    const UINT32 mixedLen = UINT32(wcslen(mixed));
    if (hasSarasa) {
      profile.set(L"DirectWrite", L"FallbackCJK", L"Sarasa UI TC");
      profile.save(home / L"ini" / L"Default.ini");
      CHECK(wait([&] {
        const auto r =
            mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI");
        return SUCCEEDED(r.hr) && r.mapped == 4 &&
               r.family == L"Sarasa UI TC";
      }));
      // Latin covered by the base family stays on the base family.
      auto r = mapLegacy(fallback.p, mixed, 0, mixedLen, L"Segoe UI");
      CHECK(SUCCEEDED(r.hr) && r.mapped >= 5 && r.family == L"Segoe UI");
      // Han runs: one run of 4, then 3, across mid-string positions.
      r = mapLegacy(fallback.p, mixed, 6, mixedLen - 6, L"Segoe UI");
      CHECK(r.mapped == 4 && r.family == L"Sarasa UI TC");
      r = mapLegacy(fallback.p, mixed, 11, mixedLen - 11, L"Segoe UI");
      CHECK(r.mapped == 3 && r.family == L"Sarasa UI TC");
      // Hangul, emoji and kana go to the native fallback.
      r = mapLegacy(fallback.p, mixed, 15, mixedLen - 15, L"Segoe UI");
      CHECK(r.mapped > 0 && r.family != L"Sarasa UI TC" &&
            !r.family.empty());
      r = mapLegacy(fallback.p, mixed, 19, mixedLen - 19, L"Segoe UI");
      CHECK(r.mapped > 0 && r.family != L"Sarasa UI TC" &&
            !r.family.empty());
      r = mapLegacy(fallback.p, L"\u30C6\u30B9\u30C8", 0, 3, L"Segoe UI");
      CHECK(r.mapped > 0 && r.family != L"Sarasa UI TC" &&
            !r.family.empty());
      // CJK punctuation and fullwidth forms.
      r = mapLegacy(fallback.p, mixed, 22, mixedLen - 22, L"Segoe UI");
      CHECK(r.mapped == 4 && r.family == L"Sarasa UI TC");
      // Multi-character calls: a run ends at the first base-covered Latin
      // character; the next call keeps the base family for Latin.
      r = mapLegacy(fallback.p, L"\u4E2D\u6587A\u4E2D", 0, 4,
                    L"Segoe UI");
      CHECK(r.mapped == 2 && r.family == L"Sarasa UI TC");
      r = mapLegacy(fallback.p, L"\u4E2D\u6587A\u4E2D", 2, 2,
                    L"Segoe UI");
      CHECK(r.mapped == 1 && r.family == L"Segoe UI");
      r = mapLegacy(fallback.p, L"\u4E2D\u6587A\u4E2D", 3, 1,
                    L"Segoe UI");
      CHECK(r.mapped == 1 && r.family == L"Sarasa UI TC");
      // Empty locale must still resolve the configured fallback.
      r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI",
                    DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                    DWRITE_FONT_STRETCH_NORMAL, L"");
      CHECK(r.mapped == 4 && r.family == L"Sarasa UI TC");
      // Weight and style requests are passed through to font matching.
      r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI",
                    DWRITE_FONT_WEIGHT_BOLD);
      CHECK(r.family == L"Sarasa UI TC" &&
            r.weight == DWRITE_FONT_WEIGHT_BOLD);
      r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI",
                    DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_ITALIC);
      CHECK(r.family == L"Sarasa UI TC" &&
            r.style == DWRITE_FONT_STYLE_ITALIC);

      // IDWriteFontFallback1::MapCharacters must apply the same policy.
      auto v = mapV1(fallback1.p, mixed, 0, mixedLen, L"Segoe UI");
      // The test profile substitutes Segoe UI -> Arial through the font-face
      // hook, so the native Fallback1 result reports the substituted face.
      CHECK(SUCCEEDED(v.hr) && v.mapped >= 5 &&
            (v.family == L"Segoe UI" || v.family == L"Arial"));
      v = mapV1(fallback1.p, mixed, 6, mixedLen - 6, L"Segoe UI");
      CHECK(v.mapped == 4 && v.family == L"Sarasa UI TC");
      v = mapV1(fallback1.p, mixed, 15, mixedLen - 15, L"Segoe UI");
      CHECK(v.mapped > 0 && v.family != L"Sarasa UI TC" &&
            !v.family.empty());
      v = mapV1(fallback1.p, mixed, 19, mixedLen - 19, L"Segoe UI");
      CHECK(v.mapped > 0 && v.family != L"Sarasa UI TC" &&
            !v.family.empty());
      v = mapV1(fallback1.p, mixed, 22, mixedLen - 22, L"Segoe UI");
      CHECK(v.mapped == 4 && v.family == L"Sarasa UI TC");
      const DWRITE_FONT_AXIS_VALUE boldAxis{DWRITE_FONT_AXIS_TAG_WEIGHT,
                                            700.f};
      v = mapV1(fallback1.p, cjkText, 0, 4, L"Segoe UI", &boldAxis, 1);
      CHECK(v.family == L"Sarasa UI TC" &&
            v.weight == DWRITE_FONT_WEIGHT_BOLD);
      const DWRITE_FONT_AXIS_VALUE italicAxis{DWRITE_FONT_AXIS_TAG_ITALIC,
                                              1.f};
      v = mapV1(fallback1.p, cjkText, 0, 4, L"Segoe UI", &italicAxis, 1);
      CHECK(v.family == L"Sarasa UI TC" &&
            v.style == DWRITE_FONT_STYLE_ITALIC);

      // UTF-16 surrogate pairs: a supplementary Han character (U+20000) is
      // covered here by MingLiU-ExtB (Sarasa lacks it) and must map as two
      // code units, not be split.
      profile.set(L"DirectWrite", L"FallbackCJK", L"MingLiU-ExtB");
      profile.save(home / L"ini" / L"Default.ini");
      const wchar_t *supp = L"\U00020000";
      CHECK(wait([&] {
        const auto s = mapLegacy(fallback.p, supp, 0, 2, L"Segoe UI");
        return SUCCEEDED(s.hr) && s.mapped == 2 &&
               s.family == L"MingLiU-ExtB";
      }));
      const auto sv = mapV1(fallback1.p, supp, 0, 2, L"Segoe UI");
      CHECK(SUCCEEDED(sv.hr) && sv.mapped == 2 &&
            sv.family == L"MingLiU-ExtB");
      std::wcout << L"dw fallback surrogate mapped=2 family=" << sv.family
                 << L"\n";
      std::wcout << L"dw fallback enabled: han/punctuation/fullwidth -> "
                 << L"Sarasa UI TC, kana/hangul/emoji native\n";
    } else {
      std::wcout << L"Sarasa UI TC not installed; skipping positive "
                    L"fallback checks\n";
    }

    // A fallback family that does not exist delegates to native behavior.
    profile.set(L"DirectWrite", L"FallbackCJK", L"YeyeType Missing Fallback");
    profile.save(home / L"ini" / L"Default.ini");
    CHECK(wait([&] {
      const auto r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI");
      return SUCCEEDED(r.hr) && r.mapped == baseline.mapped &&
             r.family == baseline.family;
    }));
    {
      const auto r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(r.mapped == baseline.mapped && r.family == baseline.family);
      const auto v = mapV1(fallback1.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(SUCCEEDED(v.hr) && v.mapped > 0 && !v.family.empty() &&
            v.family != L"YeyeType Missing Fallback");
    }
    // A target family that lacks the requested glyphs also delegates.
    profile.set(L"DirectWrite", L"FallbackCJK", L"Segoe UI");
    profile.save(home / L"ini" / L"Default.ini");
    Sleep(1200);
    {
      const auto r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(r.mapped == baseline.mapped && r.family == baseline.family);
      const auto v = mapV1(fallback1.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(SUCCEEDED(v.hr) && v.mapped == baseline.mapped &&
            v.family == baseline.family);
    }
    // An empty FallbackCJK disables the custom fallback again.
    profile.set(L"DirectWrite", L"FallbackCJK", L"");
    profile.save(home / L"ini" / L"Default.ini");
    Sleep(1200);
    {
      const auto r = mapLegacy(fallback.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(r.mapped == baseline.mapped && r.family == baseline.family);
      const auto v = mapV1(fallback1.p, cjkText, 0, 4, L"Segoe UI");
      CHECK(SUCCEEDED(v.hr) && v.mapped == baseline.mapped &&
            v.family == baseline.family);
    }
  }

  // A live configuration change must disable the detours without unloading
  // any code that other threads could still be executing.
  config.set(L"YeyeType", L"Enabled", L"0");
  config.save(home / L"MacType.ini");
  CHECK(wait([&] { return view.data->active == 0; }));
  {
    Paint paint;
    const auto before = view.data->glyphs;
    const auto params = view.data->params;
    const auto d2dCalls = view.data->d2dCalls;
    const auto d2dPerturb = view.data->d2dPerturb;
    paint.draw();
    Sleep(700);
    CHECK(view.data->glyphs == before);
    CHECK(view.data->params == params);

    // New targets no longer receive the forced AA mode or params, and text
    // drawing no longer perturbs the transform.
    detail::Com<ID2D1Factory> d2;
    CHECK(SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                      __uuidof(ID2D1Factory), nullptr,
                                      reinterpret_cast<void **>(&d2.p))));
    detail::Com<IWICImagingFactory> wic;
    CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                     CLSCTX_INPROC_SERVER,
                                     IID_PPV_ARGS(&wic.p))));
    detail::Com<IWICBitmap> bitmap;
    CHECK(SUCCEEDED(wic->CreateBitmap(200, 60, GUID_WICPixelFormat32bppPBGRA,
                                      WICBitmapCacheOnLoad, &bitmap.p)));
    detail::Com<ID2D1RenderTarget> rt;
    CHECK(SUCCEEDED(d2->CreateWicBitmapRenderTarget(
        bitmap.p, D2D1::RenderTargetProperties(), &rt.p)));
    CHECK(rt->GetTextAntialiasMode() == D2D1_TEXT_ANTIALIAS_MODE_DEFAULT);
    detail::Com<IDWriteRenderingParams> native;
    rt->GetTextRenderingParams(&native.p);
    CHECK(native.p == nullptr);
    detail::Com<IDWriteFactory> dw;
    CHECK(SUCCEEDED(DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown **>(&dw.p))));
    detail::Com<IDWriteTextFormat> fmt;
    CHECK(SUCCEEDED(dw->CreateTextFormat(
        L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 24.f, L"en-US",
        &fmt.p)));
    detail::Com<IDWriteTextLayout> layout;
    CHECK(SUCCEEDED(dw->CreateTextLayout(L"disabled", 8, fmt.p, 180.f, 50.f,
                                         &layout.p)));
    detail::Com<ID2D1SolidColorBrush> brush;
    CHECK(SUCCEEDED(
        rt->CreateSolidColorBrush(D2D1::ColorF(0.f, 0.f, 0.f), &brush.p)));
    rt->BeginDraw();
    rt->DrawTextLayout(D2D1::Point2F(4.f, 4.f), layout.p, brush.p);
    CHECK(SUCCEEDED(rt->EndDraw()));
    Sleep(600);
    CHECK(view.data->d2dCalls == d2dCalls);
    CHECK(view.data->d2dPerturb == d2dPerturb);
  }
  std::wcout << L"Hook install, GDI interception and fallback tests passed\n";
  std::error_code ec;
  fs::remove_all(root, ec);
  return 0;
} catch (const std::exception &e) {
  std::wcerr << L"HookTest failed: " << e.what() << L"\n";
  return 1;
}
