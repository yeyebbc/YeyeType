// SPDX-License-Identifier: GPL-3.0-only
// DirectWrite hooks mirroring MacType 05052e8 directwrite.cpp: rendering
// parameter selection, glyph-run analysis retries with configured rendering
// mode / grid-fit, transform perturbation to defeat pixel alignment,
// IDWriteGlyphRunAnalysis::GetAlphaBlendParams, IDWriteBitmapRenderTarget::
// DrawGlyphRun and CreateTextFormat font substitution. Windows keeps
// rasterizing glyphs; no FreeType coverage is produced here.
#include "hook_core.hpp"
#include "dw_params.hpp"
#include "graphics.hpp"
#include <algorithm>
#include <cstring>
#include <cwchar>

namespace yy::hook {
namespace {
using CreateFactory = decltype(&DWriteCreateFactory);
using CreateGlyphRunAnalysis1 = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteFactory *, const DWRITE_GLYPH_RUN *, FLOAT, const DWRITE_MATRIX *,
    DWRITE_RENDERING_MODE, DWRITE_MEASURING_MODE, FLOAT, FLOAT,
    IDWriteGlyphRunAnalysis **);
using CreateGlyphRunAnalysis2Fn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteFactory2 *, const DWRITE_GLYPH_RUN *, const DWRITE_MATRIX *,
    DWRITE_RENDERING_MODE, DWRITE_MEASURING_MODE, DWRITE_GRID_FIT_MODE,
    DWRITE_TEXT_ANTIALIAS_MODE, FLOAT, FLOAT, IDWriteGlyphRunAnalysis **);
using CreateGlyphRunAnalysis3Fn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteFactory3 *, const DWRITE_GLYPH_RUN *, const DWRITE_MATRIX *,
    DWRITE_RENDERING_MODE1, DWRITE_MEASURING_MODE, DWRITE_GRID_FIT_MODE,
    DWRITE_TEXT_ANTIALIAS_MODE, FLOAT, FLOAT, IDWriteGlyphRunAnalysis **);
using GetAlphaBlendParamsFn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteGlyphRunAnalysis *, IDWriteRenderingParams *, FLOAT *, FLOAT *,
    FLOAT *);
using GetGdiInteropFn = HRESULT(STDMETHODCALLTYPE *)(IDWriteFactory *,
                                                    IDWriteGdiInterop **);
using CreateBitmapRenderTargetFn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteGdiInterop *, HDC, UINT32, UINT32, IDWriteBitmapRenderTarget **);
using BitmapDrawGlyphRunFn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteBitmapRenderTarget *, FLOAT, FLOAT, DWRITE_MEASURING_MODE,
    const DWRITE_GLYPH_RUN *, IDWriteRenderingParams *, COLORREF, RECT *);
using CreateTextFormatFn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteFactory *, const WCHAR *, IDWriteFontCollection *,
    DWRITE_FONT_WEIGHT, DWRITE_FONT_STYLE, DWRITE_FONT_STRETCH, FLOAT,
    const WCHAR *, IDWriteTextFormat **);
using CreateFontFaceFn = HRESULT(STDMETHODCALLTYPE *)(IDWriteFont *,
                                                      IDWriteFontFace **);
using FaceRefCreateFaceFn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteFontFaceReference *, IDWriteFontFace3 **);
using FaceRefCreateSimFn = HRESULT(STDMETHODCALLTYPE *)(
    IDWriteFontFaceReference *, DWRITE_FONT_SIMULATIONS, IDWriteFontFace3 **);
using GetSystemFontFallbackFn = HRESULT(STDMETHODCALLTYPE *)(IDWriteFactory2 *,
                                                             IDWriteFontFallback **);
using AddMappingsFn = HRESULT(STDMETHODCALLTYPE *)(IDWriteFontFallbackBuilder *,
                                                   IDWriteFontFallback *);

Hook<CreateFactory> createFactory;
Hook<CreateGlyphRunAnalysis1> glyphRunAnalysis1;
Hook<CreateGlyphRunAnalysis2Fn> glyphRunAnalysis2;
Hook<CreateGlyphRunAnalysis3Fn> glyphRunAnalysis3;
Hook<GetAlphaBlendParamsFn> alphaBlendParams;
Hook<GetGdiInteropFn> getGdiInterop;
Hook<CreateBitmapRenderTargetFn> createBitmapRenderTarget;
Hook<BitmapDrawGlyphRunFn> bitmapDrawGlyphRun;
Hook<CreateTextFormatFn> createTextFormat;
Hook<CreateFontFaceFn> createFontFaceHook;
Hook<FaceRefCreateFaceFn> faceRefCreateHook;
Hook<FaceRefCreateSimFn> faceRefCreateSimHook;
Hook<GetSystemFontFallbackFn> getSystemFontFallback;
Hook<AddMappingsFn> addMappingsHook;
HRESULT STDMETHODCALLTYPE detourGetSystemFontFallback(
    IDWriteFactory2 *self, IDWriteFontFallback **out);
HRESULT STDMETHODCALLTYPE detourAddMappings(IDWriteFontFallbackBuilder *self,
                                            IDWriteFontFallback *fallback);

// IDWriteFont: CreateFontFace (13); IDWriteFont3: CreateFontFace (19);
// IDWriteFontFaceReference: CreateFontFace (3), ...WithSimulations (4).
constexpr size_t slotFontCreateFace = 13, slotFont3CreateFace = 19;
constexpr size_t slotFaceRefCreate = 3, slotFaceRefCreateSim = 4;

// IDWriteFactory: CreateTextFormat (15), GetGdiInterop (17),
// CreateGlyphRunAnalysis (23); IDWriteFactory2: GetSystemFontFallback (26),
// CreateGlyphRunAnalysis (30); IDWriteFactory3: CreateGlyphRunAnalysis (31).
// IDWriteGlyphRunAnalysis: GetAlphaBlendParams (5).
// IDWriteGdiInterop: CreateBitmapRenderTarget (7).
// IDWriteBitmapRenderTarget: DrawGlyphRun (3).
constexpr size_t slotCreateTextFormat = 15, slotGetGdiInterop = 17;
constexpr size_t slotGetSystemFontFallback = 26;
// IDWriteFontFallbackBuilder: AddMappings (4).
constexpr size_t slotBuilderAddMappings = 4;
constexpr size_t slotGlyphRun1 = 23, slotGlyphRun2 = 30, slotGlyphRun3 = 31;
constexpr size_t slotBlend = 5, slotGdiTarget = 7, slotBitmapDraw = 3;
// MacType's epsilon to disable pixel alignment through the transform.
constexpr float perturb = 1.0f / 0xFFFF;

bool factoryHooksReady = false, blendHookReady = false, gdiHooksReady = false;
bool fontHooksReady = false;
SRWLOCK fontLock = SRWLOCK_INIT;
IDWriteGdiInterop *gdiInteropGlobal = nullptr;
IDWriteFactory *factoryGlobal = nullptr;

void rememberGdiInterop(IDWriteGdiInterop *gdi) {
  if (!gdi)
    return;
  AcquireSRWLockExclusive(&fontLock);
  if (!gdiInteropGlobal) {
    gdi->AddRef();
    gdiInteropGlobal = gdi;
  }
  ReleaseSRWLockExclusive(&fontLock);
}
detail::Com<IDWriteGdiInterop> currentGdiInterop() {
  detail::Com<IDWriteGdiInterop> out;
  AcquireSRWLockShared(&fontLock);
  if (gdiInteropGlobal) {
    gdiInteropGlobal->AddRef();
    out.p = gdiInteropGlobal;
  }
  ReleaseSRWLockShared(&fontLock);
  return out;
}
void rememberFactory(IDWriteFactory *factory) {
  if (!factory)
    return;
  AcquireSRWLockExclusive(&fontLock);
  if (!factoryGlobal) {
    factory->AddRef();
    factoryGlobal = factory;
  }
  ReleaseSRWLockExclusive(&fontLock);
}
detail::Com<IDWriteFactory> currentFactory() {
  detail::Com<IDWriteFactory> out;
  AcquireSRWLockShared(&fontLock);
  if (factoryGlobal) {
    factoryGlobal->AddRef();
    out.p = factoryGlobal;
  }
  ReleaseSRWLockShared(&fontLock);
  return out;
}

void note(LONG volatile inject::HookState::*field, LONG value) {
  if (state && state->magic == inject::stateMagic)
    InterlockedExchange(&(state->*field), value);
}
void bump(volatile LONG *field, LONG amount = 1) {
  if (state && state->magic == inject::stateMagic)
    InterlockedExchangeAdd(field, amount);
}

HRESULT STDMETHODCALLTYPE detourGetAlphaBlendParams(
    IDWriteGlyphRunAnalysis *, IDWriteRenderingParams *, FLOAT *, FLOAT *,
    FLOAT *);
HRESULT STDMETHODCALLTYPE detourCreateBitmapRenderTarget(
    IDWriteGdiInterop *, HDC, UINT32, UINT32, IDWriteBitmapRenderTarget **);
HRESULT STDMETHODCALLTYPE detourBitmapDrawGlyphRun(
    IDWriteBitmapRenderTarget *, FLOAT, FLOAT, DWRITE_MEASURING_MODE,
    const DWRITE_GLYPH_RUN *, IDWriteRenderingParams *, COLORREF, RECT *);
HRESULT STDMETHODCALLTYPE detourGetGdiInterop(IDWriteFactory *,
                                              IDWriteGdiInterop **);
HRESULT STDMETHODCALLTYPE detourCreateGlyphRunAnalysis1(
    IDWriteFactory *, const DWRITE_GLYPH_RUN *, FLOAT, const DWRITE_MATRIX *,
    DWRITE_RENDERING_MODE, DWRITE_MEASURING_MODE, FLOAT, FLOAT,
    IDWriteGlyphRunAnalysis **);
HRESULT STDMETHODCALLTYPE detourCreateGlyphRunAnalysis2(
    IDWriteFactory2 *, const DWRITE_GLYPH_RUN *, const DWRITE_MATRIX *,
    DWRITE_RENDERING_MODE, DWRITE_MEASURING_MODE, DWRITE_GRID_FIT_MODE,
    DWRITE_TEXT_ANTIALIAS_MODE, FLOAT, FLOAT, IDWriteGlyphRunAnalysis **);
HRESULT STDMETHODCALLTYPE detourCreateGlyphRunAnalysis3(
    IDWriteFactory3 *, const DWRITE_GLYPH_RUN *, const DWRITE_MATRIX *,
    DWRITE_RENDERING_MODE1, DWRITE_MEASURING_MODE, DWRITE_GRID_FIT_MODE,
    DWRITE_TEXT_ANTIALIAS_MODE, FLOAT, FLOAT, IDWriteGlyphRunAnalysis **);
HRESULT STDMETHODCALLTYPE detourCreateTextFormat(
    IDWriteFactory *, const WCHAR *, IDWriteFontCollection *,
    DWRITE_FONT_WEIGHT, DWRITE_FONT_STYLE, DWRITE_FONT_STRETCH, FLOAT,
    const WCHAR *, IDWriteTextFormat **);
HRESULT STDMETHODCALLTYPE detourCreateFontFace(IDWriteFont *,
                                               IDWriteFontFace **);
HRESULT STDMETHODCALLTYPE detourFaceRefCreate(IDWriteFontFaceReference *,
                                              IDWriteFontFace3 **);
HRESULT STDMETHODCALLTYPE detourFaceRefCreateSim(
    IDWriteFontFaceReference *, DWRITE_FONT_SIMULATIONS, IDWriteFontFace3 **);
void attachFontHooks();

// Apply MacType's FontSubstitutes / ForceChangeFont mapping to a DWrite font
// face by rebuilding it from the substituted LOGFONT through the GDI interop.
void applyFontFaceSubstitution(IDWriteFontFace **face) {
  if (!face || !*face || !createFontFaceHook.original)
    return;
  auto gdi = currentGdiInterop();
  if (!gdi.p)
    return;
  LOGFONTW lf{};
  if (FAILED(gdi->ConvertFontFaceToLOGFONT(*face, &lf)))
    return;
  S replacement;
  {
    Guard guard;
    if (client.active)
      replacement = substituteFaceName(client.profile, lf.lfFaceName);
  }
  if (replacement.empty())
    return;
  wcsncpy_s(lf.lfFaceName, replacement.c_str(), _TRUNCATE);
  detail::Com<IDWriteFont> font;
  if (FAILED(gdi->CreateFontFromLOGFONT(&lf, &font.p)) || !font.p)
    return;
  detail::Com<IDWriteFontFace> created;
  if (FAILED(createFontFaceHook.original(font.p, &created.p)) || !created.p)
    return;
  (*face)->Release();
  *face = created.p;
  created.p = nullptr;
}
void applyFontFaceSubstitution3(IDWriteFontFace3 **face) {
  if (!face || !*face || !createFontFaceHook.original)
    return;
  auto gdi = currentGdiInterop();
  if (!gdi.p)
    return;
  LOGFONTW lf{};
  if (FAILED(gdi->ConvertFontFaceToLOGFONT(*face, &lf)))
    return;
  S replacement;
  {
    Guard guard;
    if (client.active)
      replacement = substituteFaceName(client.profile, lf.lfFaceName);
  }
  if (replacement.empty())
    return;
  wcsncpy_s(lf.lfFaceName, replacement.c_str(), _TRUNCATE);
  detail::Com<IDWriteFont> font;
  if (FAILED(gdi->CreateFontFromLOGFONT(&lf, &font.p)) || !font.p)
    return;
  detail::Com<IDWriteFontFace> created;
  if (FAILED(createFontFaceHook.original(font.p, &created.p)) || !created.p)
    return;
  detail::Com<IDWriteFontFace3> face3;
  if (FAILED(created.p->QueryInterface(IID_PPV_ARGS(&face3.p))) || !face3.p)
    return;
  (*face)->Release();
  *face = face3.p;
  face3.p = nullptr;
}

void attachBlendHook(IDWriteGlyphRunAnalysis *analysis) {
  if (blendHookReady || !analysis)
    return;
  auto vtable = *reinterpret_cast<void ***>(analysis);
  if (!vtable)
    return;
  blendHookReady = alphaBlendParams.install(
      reinterpret_cast<GetAlphaBlendParamsFn>(followBranch(vtable[slotBlend])),
      detourGetAlphaBlendParams);
  if (!blendHookReady)
    note(&inject::HookState::dwFailure, lastFailure.load());
}

void attachGdiInterop(IDWriteGdiInterop *gdi) {
  if (gdiHooksReady || !gdi)
    return;
  auto vtable = *reinterpret_cast<void ***>(gdi);
  if (!vtable)
    return;
  gdiHooksReady = createBitmapRenderTarget.install(
      reinterpret_cast<CreateBitmapRenderTargetFn>(
          followBranch(vtable[slotGdiTarget])),
      detourCreateBitmapRenderTarget);
  if (!gdiHooksReady)
    note(&inject::HookState::dwFailure, lastFailure.load());
}

void attachBitmapTarget(IDWriteBitmapRenderTarget *target) {
  if (!target || bitmapDrawGlyphRun.installed)
    return;
  auto vtable = *reinterpret_cast<void ***>(target);
  if (!vtable)
    return;
  if (!bitmapDrawGlyphRun.install(
          reinterpret_cast<BitmapDrawGlyphRunFn>(
              followBranch(vtable[slotBitmapDraw])),
          detourBitmapDrawGlyphRun))
    note(&inject::HookState::dwFailure, lastFailure.load());
}

HRESULT STDMETHODCALLTYPE detourCreateGlyphRunAnalysis1(
    IDWriteFactory *self, const DWRITE_GLYPH_RUN *run, FLOAT ppd,
    const DWRITE_MATRIX *transform, DWRITE_RENDERING_MODE mode,
    DWRITE_MEASURING_MODE measure, FLOAT x, FLOAT y,
    IDWriteGlyphRunAnalysis **out) {
  bump(&state->dwRuns);
  if (!active.load(std::memory_order_acquire))
    return glyphRunAnalysis1.original(self, run, ppd, transform, mode, measure,
                                      x, y, out);
  const auto cfg = graphicsParams();
  if (!cfg.enabled)
    return glyphRunAnalysis1.original(self, run, ppd, transform, mode, measure,
                                      x, y, out);
  const bool aliased = mode == DWRITE_RENDERING_MODE_ALIASED;
  HRESULT hr = E_FAIL;
  // Try DW2 with the pixels-per-dip folded into the transform.
  if (!aliased && glyphRunAnalysis2.original) {
    detail::Com<IDWriteFactory2> f;
    if (SUCCEEDED(self->QueryInterface(IID_PPV_ARGS(&f.p)))) {
      DWRITE_MATRIX m{};
      if (transform) {
        m = *transform;
        m.m11 *= ppd;
        m.m12 *= ppd;
        m.m21 *= ppd;
        m.m22 *= ppd;
        m.dx *= ppd;
        m.dy *= ppd;
      } else {
        m.m11 = ppd;
        m.m22 = ppd;
      }
      hr = glyphRunAnalysis2.original(
          f.p, run, &m, mode, measure, DWRITE_GRID_FIT_MODE_DEFAULT,
          DWRITE_TEXT_ANTIALIAS_MODE_CLEARTYPE, x, y, out);
    }
  }
  // Configured rendering mode, with the grid-fit epsilon when disabled.
  if (FAILED(hr) && !aliased) {
    DWRITE_MATRIX m{};
    const DWRITE_MATRIX *pm = transform;
    if (cfg.gridFit == DWRITE_GRID_FIT_MODE_DISABLED) {
      if (transform) {
        m = *transform;
        m.m12 += perturb;
        m.m21 += perturb;
      } else {
        m = {1, perturb, perturb, 1, 0, 0};
      }
      pm = &m;
      bump(&state->dwPerturb);
    }
    hr = glyphRunAnalysis1.original(self, run, ppd, pm, cfg.dwMode, measure, x,
                                    y, out);
  }
  if (FAILED(hr))
    hr = glyphRunAnalysis1.original(self, run, ppd, transform, mode, measure, x,
                                    y, out);
  if (SUCCEEDED(hr) && out && *out)
    attachBlendHook(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateGlyphRunAnalysis2(
    IDWriteFactory2 *self, const DWRITE_GLYPH_RUN *run,
    const DWRITE_MATRIX *transform, DWRITE_RENDERING_MODE mode,
    DWRITE_MEASURING_MODE measure, DWRITE_GRID_FIT_MODE grid,
    DWRITE_TEXT_ANTIALIAS_MODE aa, FLOAT x, FLOAT y,
    IDWriteGlyphRunAnalysis **out) {
  bump(&state->dwRuns2);
  if (!active.load(std::memory_order_acquire))
    return glyphRunAnalysis2.original(self, run, transform, mode, measure,
                                      grid, aa, x, y, out);
  const auto cfg = graphicsParams();
  if (!cfg.enabled)
    return glyphRunAnalysis2.original(self, run, transform, mode, measure,
                                      grid, aa, x, y, out);
  const bool aliased = mode == DWRITE_RENDERING_MODE_ALIASED;
  HRESULT hr = E_FAIL;
  // A newer factory may exist behind this interface; use it with the caller's
  // parameters first, exactly as MacType does.
  if (!aliased && glyphRunAnalysis3.original) {
    detail::Com<IDWriteFactory3> f;
    if (SUCCEEDED(self->QueryInterface(IID_PPV_ARGS(&f.p))))
      hr = glyphRunAnalysis3.original(
          f.p, run, transform, (DWRITE_RENDERING_MODE1)mode, measure, grid, aa,
          x, y, out);
  }
  if (FAILED(hr) && !aliased)
    hr = glyphRunAnalysis2.original(self, run, transform, cfg.dwMode, measure,
                                    cfg.gridFit, aa, x, y, out);
  if (FAILED(hr)) {
    DWRITE_MATRIX m{};
    const DWRITE_MATRIX *pm = transform;
    if (cfg.gridFit == DWRITE_GRID_FIT_MODE_DISABLED) {
      if (transform) {
        m = *transform;
        m.m12 += perturb;
        m.m21 += perturb;
      } else {
        m = {1, perturb, perturb, 1, 0, 0};
      }
      pm = &m;
      bump(&state->dwPerturb);
    }
    hr = glyphRunAnalysis2.original(self, run, pm, mode, measure, grid, aa, x,
                                    y, out);
  }
  if (FAILED(hr))
    hr = glyphRunAnalysis2.original(self, run, transform, mode, measure, grid,
                                    aa, x, y, out);
  if (SUCCEEDED(hr) && out && *out)
    attachBlendHook(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateGlyphRunAnalysis3(
    IDWriteFactory3 *self, const DWRITE_GLYPH_RUN *run,
    const DWRITE_MATRIX *transform, DWRITE_RENDERING_MODE1 mode,
    DWRITE_MEASURING_MODE measure, DWRITE_GRID_FIT_MODE grid,
    DWRITE_TEXT_ANTIALIAS_MODE aa, FLOAT x, FLOAT y,
    IDWriteGlyphRunAnalysis **out) {
  bump(&state->dwRuns2);
  if (!active.load(std::memory_order_acquire))
    return glyphRunAnalysis3.original(self, run, transform, mode, measure,
                                      grid, aa, x, y, out);
  const auto cfg = graphicsParams();
  if (!cfg.enabled)
    return glyphRunAnalysis3.original(self, run, transform, mode, measure,
                                      grid, aa, x, y, out);
  const bool aliased = mode == DWRITE_RENDERING_MODE1_ALIASED;
  HRESULT hr = E_FAIL;
  if (!aliased)
    hr = glyphRunAnalysis3.original(
        self, run, transform, (DWRITE_RENDERING_MODE1)cfg.dwMode, measure,
        cfg.gridFit, aa, x, y, out);
  if (FAILED(hr)) {
    DWRITE_MATRIX m{};
    const DWRITE_MATRIX *pm = transform;
    if (cfg.gridFit == DWRITE_GRID_FIT_MODE_DISABLED) {
      if (transform) {
        m = *transform;
        m.m12 += perturb;
        m.m21 += perturb;
      } else {
        m = {1, perturb, perturb, 1, 0, 0};
      }
      pm = &m;
      bump(&state->dwPerturb);
    }
    hr = glyphRunAnalysis3.original(self, run, pm, mode, measure, grid, aa, x,
                                    y, out);
  }
  if (FAILED(hr))
    hr = glyphRunAnalysis3.original(self, run, transform, mode, measure, grid,
                                    aa, x, y, out);
  if (SUCCEEDED(hr) && out && *out)
    attachBlendHook(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourGetAlphaBlendParams(
    IDWriteGlyphRunAnalysis *self, IDWriteRenderingParams *renderingParams,
    FLOAT *blendGamma, FLOAT *blendEnhancedContrast,
    FLOAT *blendClearTypeLevel) {
  if (!active.load(std::memory_order_acquire))
    return alphaBlendParams.original(self, renderingParams, blendGamma,
                                     blendEnhancedContrast,
                                     blendClearTypeLevel);
  auto ours = dwRenderingParams();
  IDWriteRenderingParams *use = ours.p ? ours.p : renderingParams;
  HRESULT hr = alphaBlendParams.original(self, use, blendGamma,
                                         blendEnhancedContrast,
                                         blendClearTypeLevel);
  if (FAILED(hr) && ours.p)
    hr = alphaBlendParams.original(self, renderingParams, blendGamma,
                                   blendEnhancedContrast, blendClearTypeLevel);
  if (SUCCEEDED(hr) && ours.p)
    bump(&state->params);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourGetGdiInterop(IDWriteFactory *self,
                                              IDWriteGdiInterop **out) {
  auto hr = getGdiInterop.original(self, out);
  if (SUCCEEDED(hr) && out && *out) {
    rememberGdiInterop(*out);
    attachGdiInterop(*out);
    attachFontHooks();
  }
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateBitmapRenderTarget(
    IDWriteGdiInterop *self, HDC hdc, UINT32 width, UINT32 height,
    IDWriteBitmapRenderTarget **out) {
  auto hr = createBitmapRenderTarget.original(self, hdc, width, height, out);
  if (SUCCEEDED(hr) && out && *out)
    attachBitmapTarget(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourBitmapDrawGlyphRun(
    IDWriteBitmapRenderTarget *self, FLOAT x, FLOAT y,
    DWRITE_MEASURING_MODE measure, const DWRITE_GLYPH_RUN *run,
    IDWriteRenderingParams *renderingParams, COLORREF color, RECT *blackBox) {
  if (!active.load(std::memory_order_acquire))
    return bitmapDrawGlyphRun.original(self, x, y, measure, run,
                                       renderingParams, color, blackBox);
  const auto cfg = graphicsParams();
  if (!cfg.enabled)
    return bitmapDrawGlyphRun.original(self, x, y, measure, run,
                                       renderingParams, color, blackBox);
  auto ours = dwRenderingParams();
  IDWriteRenderingParams *use = ours.p ? ours.p : renderingParams;
  HRESULT hr = E_FAIL;
  if (cfg.gridFit == DWRITE_GRID_FIT_MODE_DISABLED) {
    DWRITE_MATRIX prev{};
    if (SUCCEEDED(self->GetCurrentTransform(&prev))) {
      DWRITE_MATRIX rotate = prev;
      rotate.m12 += perturb;
      rotate.m21 += perturb;
      if (SUCCEEDED(self->SetCurrentTransform(&rotate))) {
        hr = bitmapDrawGlyphRun.original(self, x, y, measure, run, use, color,
                                         blackBox);
        self->SetCurrentTransform(&prev);
        if (SUCCEEDED(hr))
          bump(&state->dwPerturb);
      }
    }
  }
  if (FAILED(hr))
    hr = bitmapDrawGlyphRun.original(self, x, y, measure, run, use, color,
                                     blackBox);
  if (FAILED(hr) && ours.p)
    hr = bitmapDrawGlyphRun.original(self, x, y, measure, run, renderingParams,
                                     color, blackBox);
  if (SUCCEEDED(hr) && ours.p)
    bump(&state->params);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateTextFormat(
    IDWriteFactory *self, const WCHAR *familyName,
    IDWriteFontCollection *collection, DWRITE_FONT_WEIGHT weight,
    DWRITE_FONT_STYLE style, DWRITE_FONT_STRETCH stretch, FLOAT size,
    const WCHAR *locale, IDWriteTextFormat **out) {
  S replacement;
  if (active.load(std::memory_order_acquire) && familyName) {
    Guard guard;
    if (client.active)
      replacement = substituteFaceName(client.profile, familyName);
  }
  return createTextFormat.original(
      self, replacement.empty() ? familyName : replacement.c_str(), collection,
      weight, style, stretch, size, locale, out);
}

HRESULT STDMETHODCALLTYPE detourCreateFontFace(IDWriteFont *self,
                                               IDWriteFontFace **out) {
  auto hr = createFontFaceHook.original(self, out);
  if (SUCCEEDED(hr) && out && *out && active.load(std::memory_order_acquire)) {
    try {
      applyFontFaceSubstitution(out);
    } catch (...) {
    }
  }
  return hr;
}

HRESULT STDMETHODCALLTYPE detourFaceRefCreate(IDWriteFontFaceReference *self,
                                              IDWriteFontFace3 **out) {
  auto hr = faceRefCreateHook.original(self, out);
  if (SUCCEEDED(hr) && out && *out && active.load(std::memory_order_acquire)) {
    try {
      applyFontFaceSubstitution3(out);
    } catch (...) {
    }
  }
  return hr;
}

HRESULT STDMETHODCALLTYPE detourFaceRefCreateSim(
    IDWriteFontFaceReference *self, DWRITE_FONT_SIMULATIONS sims,
    IDWriteFontFace3 **out) {
  auto hr = faceRefCreateSimHook.original(self, sims, out);
  if (SUCCEEDED(hr) && out && *out && active.load(std::memory_order_acquire)) {
    try {
      applyFontFaceSubstitution3(out);
    } catch (...) {
    }
  }
  return hr;
}

void attachFontHooks() {
  if (fontHooksReady)
    return;
  auto factory = currentFactory();
  auto gdi = currentGdiInterop();
  if (!factory.p || !gdi.p)
    return;
  detail::Com<IDWriteFontCollection> collection;
  if (FAILED(factory.p->GetSystemFontCollection(&collection.p, FALSE)) ||
      !collection.p)
    return;
  detail::Com<IDWriteFontFamily> family;
  if (FAILED(collection.p->GetFontFamily(0, &family.p)) || !family.p)
    return;
  detail::Com<IDWriteFont> font;
  if (FAILED(family.p->GetFont(0, &font.p)) || !font.p)
    return;
  unsigned slots = 0;
  // MacType hooks IDWriteFont3::CreateFontFace (slot 19) when available:
  // IDWriteFont::CreateFontFace just wraps it.
  detail::Com<IDWriteFont3> font3;
  if (SUCCEEDED(font.p->QueryInterface(IID_PPV_ARGS(&font3.p))) && font3.p) {
    auto vtable = *reinterpret_cast<void ***>(font3.p);
    if (vtable &&
        createFontFaceHook.install(
            reinterpret_cast<CreateFontFaceFn>(
                followBranch(vtable[slotFont3CreateFace])),
            detourCreateFontFace))
      ++slots;
  } else {
    auto vtable = *reinterpret_cast<void ***>(font.p);
    if (vtable &&
        createFontFaceHook.install(
            reinterpret_cast<CreateFontFaceFn>(
                followBranch(vtable[slotFontCreateFace])),
            detourCreateFontFace))
      ++slots;
  }
  if (!slots)
    return;
  // Hook IDWriteFontFaceReference::CreateFontFace / WithSimulations through a
  // sample reference obtained from the face this font creates.
  detail::Com<IDWriteFontFace> face;
  if (SUCCEEDED(createFontFaceHook.original(font.p, &face.p)) && face.p) {
    detail::Com<IDWriteFontFace3> face3;
    if (SUCCEEDED(face.p->QueryInterface(IID_PPV_ARGS(&face3.p))) &&
        face3.p) {
      detail::Com<IDWriteFontFaceReference> reference;
      if (SUCCEEDED(face3.p->GetFontFaceReference(&reference.p)) &&
          reference.p) {
        auto vtable = *reinterpret_cast<void ***>(reference.p);
        if (vtable) {
          faceRefCreateHook.install(
              reinterpret_cast<FaceRefCreateFaceFn>(
                  followBranch(vtable[slotFaceRefCreate])),
              detourFaceRefCreate);
          faceRefCreateSimHook.install(
              reinterpret_cast<FaceRefCreateSimFn>(
                  followBranch(vtable[slotFaceRefCreateSim])),
              detourFaceRefCreateSim);
        }
      }
    }
  }
  fontHooksReady = true;
}

void attachFactoryHooks(IUnknown *unknown) {
  bump(&state->dwQuery);
  if (factoryHooksReady || !unknown)
    return;
  detail::Com<IDWriteFactory> f1;
  if (FAILED(unknown->QueryInterface(IID_PPV_ARGS(&f1.p))) || !f1.p)
    return;
  auto v1 = *reinterpret_cast<void ***>(f1.p);
  if (!v1)
    return;
  auto slot = [](void **vtable, size_t index) {
    return followBranch(vtable[index]);
  };
  unsigned slots = 0;
  if (glyphRunAnalysis1.install(
          reinterpret_cast<CreateGlyphRunAnalysis1>(slot(v1, slotGlyphRun1)),
          detourCreateGlyphRunAnalysis1))
    ++slots;
  if (getGdiInterop.install(
          reinterpret_cast<GetGdiInteropFn>(slot(v1, slotGetGdiInterop)),
          detourGetGdiInterop))
    ++slots;
  if (createTextFormat.install(
          reinterpret_cast<CreateTextFormatFn>(slot(v1, slotCreateTextFormat)),
          detourCreateTextFormat))
    ++slots;
  detail::Com<IDWriteFactory2> f2;
  if (SUCCEEDED(f1.p->QueryInterface(IID_PPV_ARGS(&f2.p))) && f2.p) {
    auto v2 = *reinterpret_cast<void ***>(f2.p);
    if (v2 && glyphRunAnalysis2.install(
                   reinterpret_cast<CreateGlyphRunAnalysis2Fn>(
                       slot(v2, slotGlyphRun2)),
                   detourCreateGlyphRunAnalysis2))
      ++slots;
    // DirectWrite fallback wrapper: the returned IDWriteFontFallback /
    // IDWriteFontFallback1 decides CJK fallback before the system rules and
    // delegates everything else to the native object.
    if (v2 && getSystemFontFallback.install(
                   reinterpret_cast<GetSystemFontFallbackFn>(
                       slot(v2, slotGetSystemFontFallback)),
                   detourGetSystemFontFallback))
      ++slots;
    // Native IDWriteFontFallbackBuilder::AddMappings assumes it receives a
    // DWrite fallback object and reads its implementation fields directly.
    // Unwrap our MapCharacters wrapper before it reaches that code.
    if (v2 && !addMappingsHook.installed) {
      detail::Com<IDWriteFontFallbackBuilder> builder;
      if (SUCCEEDED(f2->CreateFontFallbackBuilder(&builder.p)) &&
          builder.p) {
        auto vb = *reinterpret_cast<void ***>(builder.p);
        if (vb)
          addMappingsHook.install(
              reinterpret_cast<AddMappingsFn>(
                  slot(vb, slotBuilderAddMappings)),
              detourAddMappings);
      }
    }
  }
  detail::Com<IDWriteFactory3> f3;
  if (SUCCEEDED(f1.p->QueryInterface(IID_PPV_ARGS(&f3.p))) && f3.p) {
    auto v3 = *reinterpret_cast<void ***>(f3.p);
    if (v3 && glyphRunAnalysis3.install(
                   reinterpret_cast<CreateGlyphRunAnalysis3Fn>(
                       slot(v3, slotGlyphRun3)),
                   detourCreateGlyphRunAnalysis3))
      ++slots;
  }
  if (!slots) {
    note(&inject::HookState::dwFailure, lastFailure.load());
    return;
  }
  rememberFactory(f1.p);
  // Seed the GDI interop (which also attaches font-substitution hooks), as
  // MacType's hookFontCreation does while installing factory hooks.
  detail::Com<IDWriteGdiInterop> interop;
  if (SUCCEEDED(f1.p->GetGdiInterop(&interop.p)) && interop.p) {
    rememberGdiInterop(interop.p);
    attachGdiInterop(interop.p);
    attachFontHooks();
  }
  factoryHooksReady = true;
  note(&inject::HookState::dwSlots, LONG(slots));
  note(&inject::HookState::dwrite, 1);
}

HRESULT WINAPI detourCreateFactory(DWRITE_FACTORY_TYPE type, REFIID iid,
                                   IUnknown **factory) {
  bump(&state->dwCalls);
  auto hr = createFactory.original(type, iid, factory);
  if (SUCCEEDED(hr) && factory && *factory)
    attachFactoryHooks(*factory);
  return hr;
}

// Create rendering params through the newest available factory, mirroring
// MacType's Params::CreateParams fallback chain.
detail::Com<IDWriteRenderingParams> makeParams(const Ini &profile, bool d2d) {
  auto values = yy::dw::read(profile);
  int mode = int(values.mode);
  if (!d2d && mode == 6) // DW rendering in mode 6 is horrible
    mode = int(DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC);
  detail::Com<IDWriteRenderingParams> base;
  detail::Com<IDWriteFactory> f;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                 __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown **>(&f.p))) ||
      !f.p)
    return base;
  detail::Com<IDWriteFactory3> f3;
  if (SUCCEEDED(f.p->QueryInterface(IID_PPV_ARGS(&f3.p)))) {
    detail::Com<IDWriteRenderingParams3> p;
    if (SUCCEEDED(f3->CreateCustomRenderingParams(
            values.gamma, values.contrast, values.contrast, values.level,
            values.geometry, (DWRITE_RENDERING_MODE1)mode, values.grid,
            &p.p)) &&
        SUCCEEDED(p.p->QueryInterface(IID_PPV_ARGS(&base.p))))
      return base;
  }
  detail::Com<IDWriteFactory2> f2;
  if (SUCCEEDED(f.p->QueryInterface(IID_PPV_ARGS(&f2.p)))) {
    detail::Com<IDWriteRenderingParams2> p;
    if (SUCCEEDED(f2->CreateCustomRenderingParams(
            values.gamma, values.contrast, values.contrast, values.level,
            values.geometry, (DWRITE_RENDERING_MODE)mode, values.grid,
            &p.p)) &&
        SUCCEEDED(p.p->QueryInterface(IID_PPV_ARGS(&base.p))))
      return base;
  }
  f->CreateCustomRenderingParams(
      values.gamma, values.contrast, values.level, values.geometry,
      (DWRITE_RENDERING_MODE)mode, &base.p);
  return base;
}

struct ParamCache {
  SRWLOCK lock = SRWLOCK_INIT;
  unsigned long long serial{~0ULL};
  bool enabled{false};
  int mode{5};
  DWRITE_RENDERING_MODE dwMode{DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC};
  DWRITE_GRID_FIT_MODE grid{DWRITE_GRID_FIT_MODE_DEFAULT};
  D2D1_TEXT_ANTIALIAS_MODE aa{D2D1_TEXT_ANTIALIAS_MODE_DEFAULT};
  detail::Com<IDWriteRenderingParams> dw, d2d;
  S fallbackCjk; // [DirectWrite] FallbackCJK, empty disables the wrapper
};
ParamCache &paramCache() {
  static ParamCache c;
  return c;
}

void syncParams() {
  auto &c = paramCache();
  if (!active.load(std::memory_order_acquire)) {
    AcquireSRWLockExclusive(&c.lock);
    c.enabled = false;
    c.fallbackCjk.clear();
    ReleaseSRWLockExclusive(&c.lock);
    return;
  }
  bool on = false;
  unsigned long long serial = 0;
  {
    Guard guard;
    on = client.active;
    serial = client.profileSerial;
  }
  AcquireSRWLockExclusive(&c.lock);
  if (!on) {
    c.enabled = false;
    c.fallbackCjk.clear();
    ReleaseSRWLockExclusive(&c.lock);
    return;
  }
  if (c.enabled && c.serial == serial) {
    ReleaseSRWLockExclusive(&c.lock);
    return;
  }
  ReleaseSRWLockExclusive(&c.lock);

  Ini profile;
  bool stillOn = false;
  {
    Guard guard;
    stillOn = active.load(std::memory_order_acquire) && client.active;
    if (stillOn)
      profile = client.profile;
  }
  if (!stillOn) {
    AcquireSRWLockExclusive(&c.lock);
    c.enabled = false;
    c.fallbackCjk.clear();
    ReleaseSRWLockExclusive(&c.lock);
    return;
  }
  const bool enabled = profile.number(L"General", L"DirectWrite", 1) != 0;
  const int mode =
      int(std::clamp(profile.number(L"DirectWrite", L"RenderingMode", 5), 0.,
                     6.));
  const S fallbackCjk = profile.get(L"DirectWrite", L"FallbackCJK");
  const auto values = yy::dw::read(profile);
  const auto grid = values.grid;
  const auto aa = values.geometry == DWRITE_PIXEL_GEOMETRY_FLAT
                      ? D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE
                      : D2D1_TEXT_ANTIALIAS_MODE_DEFAULT;
  detail::Com<IDWriteRenderingParams> dw, d2d;
  if (enabled) {
    dw = makeParams(profile, false);
    d2d = makeParams(profile, true);
  }
  AcquireSRWLockExclusive(&c.lock);
  c.serial = serial;
  c.enabled = enabled;
  c.mode = mode;
  c.dwMode = DWRITE_RENDERING_MODE(mode == 6 ? 5 : mode);
  c.grid = grid;
  c.aa = aa;
  c.fallbackCjk = fallbackCjk;
  c.dw = std::move(dw);
  c.d2d = std::move(d2d);
  ReleaseSRWLockExclusive(&c.lock);
}

// --- DirectWrite CJK fallback ---------------------------------------------
// Wraps the system IDWriteFontFallback returned by
// IDWriteFactory2::GetSystemFontFallback. When [DirectWrite] FallbackCJK names
// a family, characters the base font lacks and that belong to the configured
// CJK ranges (Han and its extensions, CJK punctuation, fullwidth forms) are
// mapped to that family. Everything else - base-font coverage, kana, Hangul,
// emoji, or a glyph the target family lacks - delegates to the native
// fallback object. Both MapCharacters signatures share the same policy.

S cjkFallbackFamily() {
  S out;
  if (!active.load(std::memory_order_acquire))
    return out;
  syncParams();
  auto &c = paramCache();
  AcquireSRWLockShared(&c.lock);
  out = c.fallbackCjk;
  ReleaseSRWLockShared(&c.lock);
  return out;
}

bool cjkFallbackTarget(uint32_t cp) noexcept {
  return (cp >= 0x3400 && cp <= 0x4DBF) ||   // CJK Extension A
         (cp >= 0x4E00 && cp <= 0x9FFF) ||   // CJK Unified Ideographs
         (cp >= 0xF900 && cp <= 0xFAFF) ||   // CJK Compatibility Ideographs
         (cp >= 0x20000 && cp <= 0x2EBEF) || // Extensions B-F
         (cp >= 0x2F800 && cp <= 0x2FA1F) || // Compatibility Supplement
         (cp >= 0x30000 && cp <= 0x323AF) || // Extensions G-H
         (cp >= 0x3000 && cp <= 0x303F) ||   // CJK Symbols and Punctuation
         (cp >= 0xFF01 && cp <= 0xFF60) ||   // Fullwidth forms
         (cp >= 0xFFE0 && cp <= 0xFFE6);     // Fullwidth signs
}

// Decode one UTF-16 scalar value; returns units consumed (0 for a lone
// surrogate so the caller leaves it to the native fallback).
UINT32 decodeUtf16(const WCHAR *text, UINT32 units, uint32_t *cp) noexcept {
  if (!text || !units)
    return 0;
  const uint32_t first = uint32_t(uint16_t(text[0]));
  if (first >= 0xD800 && first <= 0xDBFF && units >= 2) {
    const uint32_t second = uint32_t(uint16_t(text[1]));
    if (second >= 0xDC00 && second <= 0xDFFF) {
      *cp = 0x10000u + ((first - 0xD800u) << 10) + (second - 0xDC00u);
      return 2;
    }
  }
  if (first >= 0xD800 && first <= 0xDFFF)
    return 0;
  *cp = first;
  return 1;
}

DWRITE_FONT_WEIGHT fallbackWeight(const DWRITE_FONT_AXIS_VALUE *axes,
                                  UINT32 count) noexcept {
  if (axes)
    for (UINT32 i = 0; i < count; ++i)
      if (axes[i].axisTag == DWRITE_FONT_AXIS_TAG_WEIGHT) {
        const float v = axes[i].value;
        if (v <= 1.f)
          return DWRITE_FONT_WEIGHT(1);
        if (v >= 1000.f)
          return DWRITE_FONT_WEIGHT(1000);
        return DWRITE_FONT_WEIGHT(int(v + 0.5f));
      }
  return DWRITE_FONT_WEIGHT_NORMAL;
}

DWRITE_FONT_STRETCH fallbackStretch(const DWRITE_FONT_AXIS_VALUE *axes,
                                    UINT32 count) noexcept {
  if (axes)
    for (UINT32 i = 0; i < count; ++i)
      if (axes[i].axisTag == DWRITE_FONT_AXIS_TAG_WIDTH) {
        const float v = axes[i].value;
        if (v <= 56.25f)
          return DWRITE_FONT_STRETCH_ULTRA_CONDENSED;
        if (v <= 68.75f)
          return DWRITE_FONT_STRETCH_EXTRA_CONDENSED;
        if (v <= 81.25f)
          return DWRITE_FONT_STRETCH_CONDENSED;
        if (v <= 93.75f)
          return DWRITE_FONT_STRETCH_SEMI_CONDENSED;
        if (v <= 106.25f)
          return DWRITE_FONT_STRETCH_NORMAL;
        if (v <= 118.75f)
          return DWRITE_FONT_STRETCH_SEMI_EXPANDED;
        if (v <= 137.5f)
          return DWRITE_FONT_STRETCH_EXPANDED;
        if (v <= 175.f)
          return DWRITE_FONT_STRETCH_EXTRA_EXPANDED;
        return DWRITE_FONT_STRETCH_ULTRA_EXPANDED;
      }
  return DWRITE_FONT_STRETCH_NORMAL;
}

DWRITE_FONT_STYLE fallbackStyle(const DWRITE_FONT_AXIS_VALUE *axes,
                                UINT32 count) noexcept {
  if (axes)
    for (UINT32 i = 0; i < count; ++i) {
      if (axes[i].axisTag == DWRITE_FONT_AXIS_TAG_ITALIC && axes[i].value >= 0.5f)
        return DWRITE_FONT_STYLE_ITALIC;
      if (axes[i].axisTag == DWRITE_FONT_AXIS_TAG_SLANT &&
          axes[i].value < -0.001f)
        return DWRITE_FONT_STYLE_OBLIQUE;
    }
  return DWRITE_FONT_STYLE_NORMAL;
}

detail::Com<IDWriteFont> matchFamilyFont(IDWriteFontCollection *collection,
                                         const WCHAR *family,
                                         DWRITE_FONT_WEIGHT weight,
                                         DWRITE_FONT_STRETCH stretch,
                                         DWRITE_FONT_STYLE style) {
  detail::Com<IDWriteFont> out;
  if (!collection || !family || !*family)
    return out;
  UINT32 index = 0;
  BOOL exists = FALSE;
  if (FAILED(collection->FindFamilyName(family, &index, &exists)) || !exists)
    return out;
  detail::Com<IDWriteFontFamily> familyObject;
  if (FAILED(collection->GetFontFamily(index, &familyObject.p)) ||
      !familyObject.p)
    return out;
  if (FAILED(familyObject->GetFirstMatchingFont(weight, stretch, style,
                                                &out.p)) ||
      !out.p)
    return out;
  return out;
}

struct CjkFallbackHit {
  detail::Com<IDWriteFont> font;
  UINT32 units = 0;
};

CjkFallbackHit tryCjkFallback(IDWriteFactory *factory,
                              IDWriteTextAnalysisSource *source,
                              UINT32 position, UINT32 length,
                              IDWriteFontCollection *collection,
                              const WCHAR *baseFamily,
                              DWRITE_FONT_WEIGHT weight,
                              DWRITE_FONT_STRETCH stretch,
                              DWRITE_FONT_STYLE style, const S &family) {
  CjkFallbackHit hit;
  if (!factory || !source || !length || family.empty())
    return hit;
  const WCHAR *text = nullptr;
  UINT32 available = 0;
  if (FAILED(source->GetTextAtPosition(position, &text, &available)) || !text ||
      !available)
    return hit;
  if (available > length)
    available = length;
  uint32_t first = 0;
  if (!decodeUtf16(text, available, &first) || !cjkFallbackTarget(first))
    return hit;
  detail::Com<IDWriteFontCollection> system;
  auto systemCollection = [&]() -> IDWriteFontCollection * {
    if (!system.p)
      factory->GetSystemFontCollection(&system.p, FALSE);
    return system.p;
  };
  IDWriteFontCollection *coll = collection ? collection : systemCollection();
  if (!coll)
    return hit;
  // Preserve the base font whenever it already has this glyph.
  detail::Com<IDWriteFont> baseFont =
      matchFamilyFont(coll, baseFamily, weight, stretch, style);
  if (!baseFont.p) {
    IDWriteFontCollection *sys = systemCollection();
    if (sys && sys != coll)
      baseFont = matchFamilyFont(sys, baseFamily, weight, stretch, style);
  }
  if (baseFont.p) {
    BOOL exists = FALSE;
    if (SUCCEEDED(baseFont->HasCharacter(first, &exists)) && exists)
      return hit;
  }
  detail::Com<IDWriteFont> target =
      matchFamilyFont(coll, family.c_str(), weight, stretch, style);
  if (!target.p) {
    IDWriteFontCollection *sys = systemCollection();
    if (sys && sys != coll)
      target = matchFamilyFont(sys, family.c_str(), weight, stretch, style);
  }
  if (!target.p)
    return hit;
  // Map the longest leading run of target-range characters the base font
  // lacks and the target family actually covers. Surrogate pairs count as
  // their two UTF-16 code units.
  UINT32 mapped = 0;
  for (UINT32 i = 0; i < available;) {
    uint32_t cp = 0;
    const UINT32 used = decodeUtf16(text + i, available - i, &cp);
    if (!used || !cjkFallbackTarget(cp))
      break;
    if (baseFont.p) {
      BOOL baseHas = FALSE;
      if (SUCCEEDED(baseFont->HasCharacter(cp, &baseHas)) && baseHas)
        break;
    }
    BOOL targetHas = FALSE;
    if (FAILED(target->HasCharacter(cp, &targetHas)) || !targetHas)
      break;
    mapped += used;
    i += used;
  }
  if (!mapped)
    return hit;
  hit.font = std::move(target);
  hit.units = mapped;
  return hit;
}

SRWLOCK fallbackWrapperLock = SRWLOCK_INIT;
class CjkFontFallback *fallbackWrapperHead = nullptr;

class CjkFontFallback final : public IDWriteFontFallback1 {
  LONG refs = 1;
  detail::Com<IDWriteFactory2> factory;
  detail::Com<IDWriteFontFallback> inner;
  detail::Com<IDWriteFontFallback1> inner1;
  CjkFontFallback *nextWrapper = nullptr;

public:
  CjkFontFallback(IDWriteFactory2 *owner, IDWriteFontFallback *native) {
    if (owner) {
      owner->AddRef();
      factory.p = owner;
    }
    if (native) {
      native->AddRef();
      inner.p = native;
      if (FAILED(native->QueryInterface(__uuidof(IDWriteFontFallback1),
                                        reinterpret_cast<void **>(&inner1.p))))
        inner1.p = nullptr;
    }
    AcquireSRWLockExclusive(&fallbackWrapperLock);
    nextWrapper = fallbackWrapperHead;
    fallbackWrapperHead = this;
    ReleaseSRWLockExclusive(&fallbackWrapperLock);
  }
  ~CjkFontFallback() {
    AcquireSRWLockExclusive(&fallbackWrapperLock);
    CjkFontFallback **link = &fallbackWrapperHead;
    while (*link && *link != this)
      link = &(*link)->nextWrapper;
    if (*link)
      *link = nextWrapper;
    ReleaseSRWLockExclusive(&fallbackWrapperLock);
  }

  // Translate one of our wrappers back to the native fallback object it
  // delegates to. Other pointers are returned unchanged.
  static IDWriteFontFallback *unwrap(IDWriteFontFallback *fallback) {
    if (!fallback)
      return fallback;
    AcquireSRWLockShared(&fallbackWrapperLock);
    for (CjkFontFallback *w = fallbackWrapperHead; w;
         w = w->nextWrapper) {
      if (static_cast<IDWriteFontFallback *>(w) == fallback) {
        if (w->inner.p)
          fallback = w->inner.p;
        break;
      }
    }
    ReleaseSRWLockShared(&fallbackWrapperLock);
    return fallback;
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
    if (!out)
      return E_POINTER;
    if (iid == __uuidof(IUnknown)) {
      *out = static_cast<IUnknown *>(static_cast<IDWriteFontFallback1 *>(this));
    } else if (iid == __uuidof(IDWriteFontFallback)) {
      *out = static_cast<IDWriteFontFallback *>(this);
    } else if (iid == __uuidof(IDWriteFontFallback1)) {
      *out = static_cast<IDWriteFontFallback1 *>(this);
    } else {
      *out = nullptr;
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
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

  HRESULT STDMETHODCALLTYPE MapCharacters(
      IDWriteTextAnalysisSource *source, UINT32 position, UINT32 length,
      IDWriteFontCollection *collection, WCHAR const *baseFamily,
      DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style,
      DWRITE_FONT_STRETCH stretch, UINT32 *mappedLength,
      IDWriteFont **mappedFont, FLOAT *scale) override {
    if (!inner.p)
      return E_FAIL;
    const S family = cjkFallbackFamily();
    if (!family.empty() && mappedLength && mappedFont) {
      try {
        auto hit = tryCjkFallback(factory.p, source, position, length,
                                  collection, baseFamily, weight, stretch,
                                  style, family);
        if (hit.font.p && hit.units) {
          hit.font.p->AddRef();
          *mappedFont = hit.font.p;
          *mappedLength = hit.units;
          if (scale)
            *scale = 1.0f;
          return S_OK;
        }
      } catch (...) {
      }
    }
    return inner.p->MapCharacters(source, position, length, collection,
                                  baseFamily, weight, style, stretch,
                                  mappedLength, mappedFont, scale);
  }

  HRESULT STDMETHODCALLTYPE MapCharacters(
      IDWriteTextAnalysisSource *source, UINT32 position, UINT32 length,
      IDWriteFontCollection *collection, WCHAR const *baseFamily,
      DWRITE_FONT_AXIS_VALUE const *axes, UINT32 axisCount,
      UINT32 *mappedLength, FLOAT *scale,
      IDWriteFontFace5 **mappedFace) override {
    const S family = cjkFallbackFamily();
    if (!family.empty() && mappedLength && mappedFace) {
      try {
        auto hit = tryCjkFallback(
            factory.p, source, position, length, collection, baseFamily,
            fallbackWeight(axes, axisCount), fallbackStretch(axes, axisCount),
            fallbackStyle(axes, axisCount), family);
        if (hit.font.p && hit.units) {
          detail::Com<IDWriteFontFace> face;
          if (SUCCEEDED(hit.font->CreateFontFace(&face.p)) && face.p) {
            detail::Com<IDWriteFontFace5> face5;
            if (SUCCEEDED(face.p->QueryInterface(
                              __uuidof(IDWriteFontFace5),
                              reinterpret_cast<void **>(&face5.p))) &&
                face5.p) {
              *mappedFace = face5.p;
              face5.p = nullptr; // transfer one reference to the caller
              *mappedLength = hit.units;
              if (scale)
                *scale = 1.0f;
              return S_OK;
            }
          }
        }
      } catch (...) {
      }
    }
    if (inner1.p)
      return inner1.p->MapCharacters(source, position, length, collection,
                                     baseFamily, axes, axisCount, mappedLength,
                                     scale, mappedFace);
    return E_NOINTERFACE;
  }
};

HRESULT STDMETHODCALLTYPE detourGetSystemFontFallback(
    IDWriteFactory2 *self, IDWriteFontFallback **out) {
  if (!getSystemFontFallback.original)
    return E_FAIL;
  const HRESULT hr = getSystemFontFallback.original(self, out);
  if (SUCCEEDED(hr) && out && *out && self) {
    try {
      auto *wrapper = new CjkFontFallback(self, *out);
      (*out)->Release();
      *out = static_cast<IDWriteFontFallback *>(wrapper);
    } catch (...) {
    }
  }
  return hr;
}

HRESULT STDMETHODCALLTYPE detourAddMappings(IDWriteFontFallbackBuilder *self,
                                            IDWriteFontFallback *fallback) {
  if (!addMappingsHook.original)
    return E_FAIL;
  return addMappingsHook.original(self, CjkFontFallback::unwrap(fallback));
}
} // namespace

GraphicsParams graphicsParams() {
  GraphicsParams out;
  if (!active.load(std::memory_order_acquire))
    return out;
  syncParams();
  auto &c = paramCache();
  AcquireSRWLockShared(&c.lock);
  out.enabled = c.enabled;
  out.renderingMode = c.mode;
  out.dwMode = c.dwMode;
  out.gridFit = c.grid;
  out.antialias = c.aa;
  ReleaseSRWLockShared(&c.lock);
  return out;
}

detail::Com<IDWriteRenderingParams> dwRenderingParams() {
  detail::Com<IDWriteRenderingParams> out;
  if (!active.load(std::memory_order_acquire))
    return out;
  syncParams();
  auto &c = paramCache();
  AcquireSRWLockShared(&c.lock);
  if (c.enabled && c.dw.p) {
    c.dw.p->AddRef();
    out.p = c.dw.p;
  }
  ReleaseSRWLockShared(&c.lock);
  return out;
}

detail::Com<IDWriteRenderingParams> d2dRenderingParams() {
  detail::Com<IDWriteRenderingParams> out;
  if (!active.load(std::memory_order_acquire))
    return out;
  syncParams();
  auto &c = paramCache();
  AcquireSRWLockShared(&c.lock);
  if (c.enabled && c.d2d.p) {
    c.d2d.p->AddRef();
    out.p = c.d2d.p;
  }
  ReleaseSRWLockShared(&c.lock);
  return out;
}

bool installDWrite() {
  auto module = GetModuleHandleW(L"dwrite.dll");
  if (!module)
    module = LoadLibraryW(L"dwrite.dll");
  if (!module)
    return false;
  auto entry = reinterpret_cast<CreateFactory>(
      GetProcAddress(module, "DWriteCreateFactory"));
  if (!entry)
    return false;
  bool ok = createFactory.install(
      reinterpret_cast<CreateFactory>(
          followBranch(reinterpret_cast<void *>(entry))),
      reinterpret_cast<CreateFactory>(&detourCreateFactory));
  if (ok)
    note(&inject::HookState::dwFactory, 1);
  // Do not wait for the host's next factory creation: processes injected after
  // startup already hold one. One temporary factory reaches the shared vtable.
  if (ok) {
    detail::Com<IDWriteFactory> temp;
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                        reinterpret_cast<IUnknown **>(&temp.p));
  }
  return ok;
}
} // namespace yy::hook
