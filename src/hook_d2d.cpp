// SPDX-License-Identifier: GPL-3.0-only
// Direct2D hooks mirroring MacType 05052e8 directwrite.cpp / hooklist.h:
//   D2D1CreateFactory / D2D1CreateDevice / D2D1CreateDeviceContext exports
//   propagate hooking to factories, devices and render targets exactly like
//   MacType's HookFactory / HookDevice / HookRenderTarget graph.
// Render-target text methods (DrawText / DrawTextLayout / DrawGlyphRun /
// DrawGlyphRun1) perturb the transform by 1/0xFFFF when grid fitting is
// disabled; SetTextAntialiasMode and SetTextRenderingParams force the
// configured values, and freshly created render targets / device contexts
// receive those settings immediately. Windows keeps rasterizing every glyph;
// no FreeType coverage or bitmaps are produced here.
#include "hook_core.hpp"
#include "raster.hpp"
#include <d2d1.h>
#include <d2d1_1.h>
#include <d2d1_2.h>
#include <d2d1_3.h>
#include <d3d11.h>
#include <dxgi.h>
#include <dwrite.h>
#include <wincodec.h>
#include <vector>

namespace yy::hook {
namespace {
using DrawTextFn = void(STDMETHODCALLTYPE *)(
    ID2D1RenderTarget *, const WCHAR *, UINT, IDWriteTextFormat *,
    const D2D1_RECT_F *, ID2D1Brush *, D2D1_DRAW_TEXT_OPTIONS,
    DWRITE_MEASURING_MODE);
using DrawTextLayoutFn = void(STDMETHODCALLTYPE *)(
    ID2D1RenderTarget *, D2D1_POINT_2F, IDWriteTextLayout *, ID2D1Brush *,
    D2D1_DRAW_TEXT_OPTIONS);
using DrawGlyphRunFn = void(STDMETHODCALLTYPE *)(
    ID2D1RenderTarget *, D2D1_POINT_2F, const DWRITE_GLYPH_RUN *, ID2D1Brush *,
    DWRITE_MEASURING_MODE);
using DrawGlyphRun1Fn = void(STDMETHODCALLTYPE *)(
    ID2D1DeviceContext *, D2D1_POINT_2F, const DWRITE_GLYPH_RUN *,
    const DWRITE_GLYPH_RUN_DESCRIPTION *, ID2D1Brush *,
    DWRITE_MEASURING_MODE);
using SetAntialiasFn = void(STDMETHODCALLTYPE *)(ID2D1RenderTarget *,
                                                 D2D1_TEXT_ANTIALIAS_MODE);
using SetTextParamsFn = void(STDMETHODCALLTYPE *)(ID2D1RenderTarget *,
                                                  IDWriteRenderingParams *);
using CreateCompatibleFn = HRESULT(STDMETHODCALLTYPE *)(
    ID2D1RenderTarget *, const D2D1_SIZE_F *, const D2D1_SIZE_U *,
    const D2D1_PIXEL_FORMAT *, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS,
    ID2D1BitmapRenderTarget **);
using CreateWicFn = HRESULT(STDMETHODCALLTYPE *)(
    ID2D1Factory *, IWICBitmap *, const D2D1_RENDER_TARGET_PROPERTIES *,
    ID2D1RenderTarget **);
using CreateHwndFn = HRESULT(STDMETHODCALLTYPE *)(
    ID2D1Factory *, const D2D1_RENDER_TARGET_PROPERTIES *,
    const D2D1_HWND_RENDER_TARGET_PROPERTIES *, ID2D1HwndRenderTarget **);
using CreateDcFn = HRESULT(STDMETHODCALLTYPE *)(
    ID2D1Factory *, const D2D1_RENDER_TARGET_PROPERTIES *,
    ID2D1DCRenderTarget **);
using CreateDxgiFn = HRESULT(STDMETHODCALLTYPE *)(
    ID2D1Factory *, IDXGISurface *, const D2D1_RENDER_TARGET_PROPERTIES *,
    ID2D1RenderTarget **);
using CreateDeviceFn = HRESULT(STDMETHODCALLTYPE *)(void *, IDXGIDevice *,
                                                    void **);
using CreateContextFn = HRESULT(STDMETHODCALLTYPE *)(
    void *, D2D1_DEVICE_CONTEXT_OPTIONS, void **);
using CreateFactoryExportFn = HRESULT(WINAPI *)(D2D1_FACTORY_TYPE, REFIID,
                                                const D2D1_FACTORY_OPTIONS *,
                                                void **);
using CreateDeviceExportFn = HRESULT(WINAPI *)(IDXGIDevice *,
                                               const D2D1_CREATION_PROPERTIES *,
                                               ID2D1Device **);
using CreateContextExportFn = HRESULT(WINAPI *)(
    IDXGISurface *, const D2D1_CREATION_PROPERTIES *,
    ID2D1DeviceContext **);

// D2D 1.0 render targets and D2D 1.1 device contexts are separate
// implementations in d2d1.dll, so both sets of method bodies are patched.
constexpr int targets = 2;
Hook<DrawTextFn> drawTextHooks[targets];
Hook<DrawTextLayoutFn> drawTextLayoutHooks[targets];
Hook<DrawGlyphRunFn> drawGlyphRunHooks[targets];
Hook<SetAntialiasFn> setAntialiasHooks[targets];
Hook<SetTextParamsFn> setTextParamsHooks[targets];
Hook<DrawGlyphRun1Fn> drawGlyphRun1Hooks[targets];
Hook<CreateCompatibleFn> createCompatibleHooks[targets];
Hook<CreateWicFn> createWicHook;
Hook<CreateHwndFn> createHwndHook;
Hook<CreateDcFn> createDcHook;
Hook<CreateDxgiFn> createDxgiHook;
// ID2D1Factory1..7::CreateDevice (slots 17, 27..32).
Hook<CreateDeviceFn> createDeviceHooks[7];
// ID2D1Device..6::CreateDeviceContext (slots 4, 11, 12, 15, 16, 19, 20).
Hook<CreateContextFn> createContextHooks[7];
Hook<CreateFactoryExportFn> createFactoryExport;
Hook<CreateDeviceExportFn> createDeviceExport;
Hook<CreateContextExportFn> createContextExport;

// ID2D1ResourceVtbl (4) + 11 Create* + 12 Draw* before DrawText.
constexpr size_t slotCreateCompatible = 12;
constexpr size_t slotDrawText = 27, slotDrawTextLayout = 28,
                 slotDrawGlyphRun = 29, slotSetAntialias = 34,
                 slotSetTextParams = 36, slotDrawGlyphRun1 = 82;
constexpr size_t slotFactoryWic = 13, slotFactoryHwnd = 14,
                 slotFactoryDxgi = 15, slotFactoryDc = 16;
constexpr size_t factoryDeviceSlots[7]{17, 27, 28, 29, 30, 31, 32};
constexpr size_t deviceContextSlots[7]{4, 11, 12, 15, 16, 19, 20};
constexpr float perturb = 1.0f / 0xFFFF;

unsigned slotsTotal = 0;
unsigned glyphRun1Count = 0;
bool groupUsed[targets]{};
bool contextReady = false;
std::vector<void *> hookedBodies;

void bump(volatile LONG *field, LONG amount = 1) {
  if (state && state->magic == inject::stateMagic)
    InterlockedExchangeAdd(field, amount);
}

template <class Fn>
bool attach(Hook<Fn> &hook, void *entry, Fn detour) {
  if (!entry)
    return false;
  void *body = followBranch(entry);
  for (void *seen : hookedBodies)
    if (seen == body)
      return false;
  if (!hook.install(reinterpret_cast<Fn>(body), detour))
    return false;
  hookedBodies.push_back(body);
  return true;
}

bool bodyHooked(void *entry) {
  if (!entry)
    return true;
  void *body = followBranch(entry);
  for (void *seen : hookedBodies)
    if (seen == body)
      return true;
  return false;
}

void initTarget(IUnknown *unknown) {
  const auto cfg = graphicsParams();
  if (!cfg.enabled || !unknown)
    return;
  detail::Com<ID2D1RenderTarget> target;
  if (FAILED(unknown->QueryInterface(IID_PPV_ARGS(&target.p))) || !target.p)
    return;
  target->SetTextAntialiasMode(cfg.antialias);
  auto params = d2dRenderingParams();
  if (params.p)
    target->SetTextRenderingParams(params.p);
}

void hookFactory(IUnknown *unknown);
void hookDevice(IUnknown *unknown);
void hookRenderTarget(IUnknown *unknown);

// --- draw detours: grid-fit epsilon around the original call -------------

template <int N>
void STDMETHODCALLTYPE detourDrawText(ID2D1RenderTarget *self,
                                      const WCHAR *text, UINT length,
                                      IDWriteTextFormat *format,
                                      const D2D1_RECT_F *rect,
                                      ID2D1Brush *brush,
                                      D2D1_DRAW_TEXT_OPTIONS options,
                                      DWRITE_MEASURING_MODE mode) {
  const auto cfg = graphicsParams();
  if (!cfg.enabled) {
    drawTextHooks[N].original(self, text, length, format, rect, brush, options,
                              mode);
    return;
  }
  bump(&state->d2dCalls);
  if (cfg.gridFit != DWRITE_GRID_FIT_MODE_DISABLED) {
    drawTextHooks[N].original(self, text, length, format, rect, brush, options,
                              mode);
    return;
  }
  D2D1_MATRIX_3X2_F prev{};
  self->GetTransform(&prev);
  D2D1_MATRIX_3X2_F rotate = prev;
  rotate.m12 += perturb;
  rotate.m21 += perturb;
  self->SetTransform(&rotate);
  drawTextHooks[N].original(self, text, length, format, rect, brush, options,
                            mode);
  self->SetTransform(&prev);
  bump(&state->d2dPerturb);
}

template <int N>
void STDMETHODCALLTYPE detourDrawTextLayout(ID2D1RenderTarget *self,
                                            D2D1_POINT_2F origin,
                                            IDWriteTextLayout *layout,
                                            ID2D1Brush *brush,
                                            D2D1_DRAW_TEXT_OPTIONS options) {
  const auto cfg = graphicsParams();
  if (!cfg.enabled) {
    drawTextLayoutHooks[N].original(self, origin, layout, brush, options);
    return;
  }
  bump(&state->d2dCalls);
  if (cfg.gridFit != DWRITE_GRID_FIT_MODE_DISABLED) {
    drawTextLayoutHooks[N].original(self, origin, layout, brush, options);
    return;
  }
  D2D1_MATRIX_3X2_F prev{};
  self->GetTransform(&prev);
  D2D1_MATRIX_3X2_F rotate = prev;
  rotate.m12 += perturb;
  rotate.m21 += perturb;
  self->SetTransform(&rotate);
  drawTextLayoutHooks[N].original(self, origin, layout, brush, options);
  self->SetTransform(&prev);
  bump(&state->d2dPerturb);
}

template <int N>
void STDMETHODCALLTYPE detourDrawGlyphRun(ID2D1RenderTarget *self,
                                          D2D1_POINT_2F origin,
                                          const DWRITE_GLYPH_RUN *run,
                                          ID2D1Brush *brush,
                                          DWRITE_MEASURING_MODE mode) {
  const auto cfg = graphicsParams();
  if (!cfg.enabled) {
    drawGlyphRunHooks[N].original(self, origin, run, brush, mode);
    return;
  }
  bump(&state->d2dCalls);
  if (cfg.gridFit != DWRITE_GRID_FIT_MODE_DISABLED) {
    drawGlyphRunHooks[N].original(self, origin, run, brush, mode);
    return;
  }
  D2D1_MATRIX_3X2_F prev{};
  self->GetTransform(&prev);
  D2D1_MATRIX_3X2_F rotate = prev;
  rotate.m12 += perturb;
  rotate.m21 += perturb;
  self->SetTransform(&rotate);
  drawGlyphRunHooks[N].original(self, origin, run, brush, mode);
  self->SetTransform(&prev);
  bump(&state->d2dPerturb);
}

template <int N>
void STDMETHODCALLTYPE detourDrawGlyphRun1(
    ID2D1DeviceContext *self, D2D1_POINT_2F origin,
    const DWRITE_GLYPH_RUN *run, const DWRITE_GLYPH_RUN_DESCRIPTION *desc,
    ID2D1Brush *brush, DWRITE_MEASURING_MODE mode) {
  const auto cfg = graphicsParams();
  if (!cfg.enabled) {
    drawGlyphRun1Hooks[N].original(self, origin, run, desc, brush, mode);
    return;
  }
  bump(&state->d2dCalls);
  if (cfg.gridFit != DWRITE_GRID_FIT_MODE_DISABLED) {
    drawGlyphRun1Hooks[N].original(self, origin, run, desc, brush, mode);
    return;
  }
  D2D1_MATRIX_3X2_F prev{};
  self->GetTransform(&prev);
  D2D1_MATRIX_3X2_F rotate = prev;
  rotate.m12 += perturb;
  rotate.m21 += perturb;
  self->SetTransform(&rotate);
  drawGlyphRun1Hooks[N].original(self, origin, run, desc, brush, mode);
  self->SetTransform(&prev);
  bump(&state->d2dPerturb);
}

// --- parameter detours ----------------------------------------------------

template <int N>
void STDMETHODCALLTYPE detourSetAntialias(ID2D1RenderTarget *self,
                                          D2D1_TEXT_ANTIALIAS_MODE mode) {
  const auto cfg = graphicsParams();
  if (cfg.enabled) {
    bump(&state->d2dCalls);
    setAntialiasHooks[N].original(self, cfg.antialias);
    return;
  }
  setAntialiasHooks[N].original(self, mode);
}

template <int N>
void STDMETHODCALLTYPE detourSetTextParams(ID2D1RenderTarget *self,
                                           IDWriteRenderingParams *params) {
  const auto cfg = graphicsParams();
  if (cfg.enabled) {
    bump(&state->d2dCalls);
    auto ours = d2dRenderingParams();
    if (ours.p) {
      setTextParamsHooks[N].original(self, ours.p);
      bump(&state->params);
      return;
    }
  }
  setTextParamsHooks[N].original(self, params);
}

// --- creation detours: hand new targets the configured text state ---------

HRESULT STDMETHODCALLTYPE detourCreateWic(ID2D1Factory *self,
                                          IWICBitmap *bitmap,
                                          const D2D1_RENDER_TARGET_PROPERTIES *props,
                                          ID2D1RenderTarget **out) {
  auto hr = createWicHook.original(self, bitmap, props, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateHwnd(
    ID2D1Factory *self, const D2D1_RENDER_TARGET_PROPERTIES *props,
    const D2D1_HWND_RENDER_TARGET_PROPERTIES *hwndProps,
    ID2D1HwndRenderTarget **out) {
  auto hr = createHwndHook.original(self, props, hwndProps, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateDc(
    ID2D1Factory *self, const D2D1_RENDER_TARGET_PROPERTIES *props,
    ID2D1DCRenderTarget **out) {
  auto hr = createDcHook.original(self, props, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(*out);
  return hr;
}

HRESULT STDMETHODCALLTYPE detourCreateDxgi(
    ID2D1Factory *self, IDXGISurface *surface,
    const D2D1_RENDER_TARGET_PROPERTIES *props, ID2D1RenderTarget **out) {
  auto hr = createDxgiHook.original(self, surface, props, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(*out);
  return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE detourCreateCompatible(
    ID2D1RenderTarget *self, const D2D1_SIZE_F *size,
    const D2D1_SIZE_U *pixelSize, const D2D1_PIXEL_FORMAT *format,
    D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS options,
    ID2D1BitmapRenderTarget **out) {
  auto hr = createCompatibleHooks[N].original(self, size, pixelSize, format,
                                              options, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(*out);
  return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE detourCreateDevice(void *self, IDXGIDevice *dxgi,
                                             void **out) {
  auto hr = createDeviceHooks[N].original(self, dxgi, out);
  if (SUCCEEDED(hr) && out && *out)
    hookDevice(reinterpret_cast<IUnknown *>(*out));
  return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE detourCreateContext(void *self,
                                              D2D1_DEVICE_CONTEXT_OPTIONS options,
                                              void **out) {
  auto hr = createContextHooks[N].original(self, options, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(reinterpret_cast<IUnknown *>(*out));
  return hr;
}

// --- export detours -------------------------------------------------------

HRESULT WINAPI detourCreateFactoryExport(D2D1_FACTORY_TYPE type, REFIID iid,
                                         const D2D1_FACTORY_OPTIONS *options,
                                         void **out) {
  auto hr = createFactoryExport.original(type, iid, options, out);
  if (SUCCEEDED(hr) && out && *out)
    hookFactory(reinterpret_cast<IUnknown *>(*out));
  return hr;
}

HRESULT WINAPI detourCreateDeviceExport(
    IDXGIDevice *dxgi, const D2D1_CREATION_PROPERTIES *props,
    ID2D1Device **out) {
  auto hr = createDeviceExport.original(dxgi, props, out);
  if (SUCCEEDED(hr) && out && *out)
    hookDevice(*out);
  return hr;
}

HRESULT WINAPI detourCreateContextExport(
    IDXGISurface *surface, const D2D1_CREATION_PROPERTIES *props,
    ID2D1DeviceContext **out) {
  auto hr = createContextExport.original(surface, props, out);
  if (SUCCEEDED(hr) && out && *out)
    hookRenderTarget(*out);
  return hr;
}

// --- hook propagation -----------------------------------------------------

void noteD2d() {
  if (state && state->magic == inject::stateMagic) {
    InterlockedExchange(&state->d2dSlots, LONG(slotsTotal));
    InterlockedExchange(&state->d2d, slotsTotal ? 1 : 0);
    InterlockedExchange(&state->d2dCtx, contextReady ? 1 : 0);
  }
}

void ensureGlyphRun1(IUnknown *unknown) {
  if (glyphRun1Count >= targets || !unknown)
    return;
  detail::Com<ID2D1DeviceContext> context;
  if (FAILED(unknown->QueryInterface(IID_PPV_ARGS(&context.p))) || !context.p)
    return;
  auto vtable = *reinterpret_cast<void ***>(context.p);
  if (!vtable)
    return;
  if (bodyHooked(vtable[slotDrawGlyphRun1]))
    return;
  if (attach(drawGlyphRun1Hooks[glyphRun1Count],
             vtable[slotDrawGlyphRun1],
             glyphRun1Count == 0 ? &detourDrawGlyphRun1<0>
                                 : &detourDrawGlyphRun1<1>)) {
    ++glyphRun1Count;
    ++slotsTotal;
  }
}

bool attachTargetSlots(int group, void **vtable) {
  if (!vtable)
    return false;
  unsigned before = slotsTotal;
  if (group == 0) {
    if (attach(drawTextHooks[0], vtable[slotDrawText], &detourDrawText<0>))
      ++slotsTotal;
    if (attach(drawTextLayoutHooks[0], vtable[slotDrawTextLayout],
               &detourDrawTextLayout<0>))
      ++slotsTotal;
    if (attach(drawGlyphRunHooks[0], vtable[slotDrawGlyphRun],
               &detourDrawGlyphRun<0>))
      ++slotsTotal;
    if (attach(setAntialiasHooks[0], vtable[slotSetAntialias],
               &detourSetAntialias<0>))
      ++slotsTotal;
    if (attach(setTextParamsHooks[0], vtable[slotSetTextParams],
               &detourSetTextParams<0>))
      ++slotsTotal;
    if (attach(createCompatibleHooks[0], vtable[slotCreateCompatible],
               &detourCreateCompatible<0>))
      ++slotsTotal;
  } else {
    if (attach(drawTextHooks[1], vtable[slotDrawText], &detourDrawText<1>))
      ++slotsTotal;
    if (attach(drawTextLayoutHooks[1], vtable[slotDrawTextLayout],
               &detourDrawTextLayout<1>))
      ++slotsTotal;
    if (attach(drawGlyphRunHooks[1], vtable[slotDrawGlyphRun],
               &detourDrawGlyphRun<1>))
      ++slotsTotal;
    if (attach(setAntialiasHooks[1], vtable[slotSetAntialias],
               &detourSetAntialias<1>))
      ++slotsTotal;
    if (attach(setTextParamsHooks[1], vtable[slotSetTextParams],
               &detourSetTextParams<1>))
      ++slotsTotal;
    if (attach(createCompatibleHooks[1], vtable[slotCreateCompatible],
               &detourCreateCompatible<1>))
      ++slotsTotal;
  }
  return slotsTotal > before;
}

void ensureTargetHooks(IUnknown *unknown) {
  if (!unknown)
    return;
  detail::Com<ID2D1RenderTarget> target;
  if (FAILED(unknown->QueryInterface(IID_PPV_ARGS(&target.p))) || !target.p)
    return;
  auto vtable = *reinterpret_cast<void ***>(target.p);
  if (!vtable)
    return;
  if (!bodyHooked(vtable[slotDrawTextLayout])) {
    for (int group = 0; group < targets; ++group) {
      if (groupUsed[group])
        continue;
      if (attachTargetSlots(group, vtable)) {
        groupUsed[group] = true;
        break;
      }
    }
  }
  detail::Com<ID2D1DeviceContext> asContext;
  if (SUCCEEDED(unknown->QueryInterface(IID_PPV_ARGS(&asContext.p))) &&
      asContext.p)
    contextReady = true;
  ensureGlyphRun1(unknown);
}

void hookRenderTarget(IUnknown *unknown) {
  if (!unknown)
    return;
  ensureTargetHooks(unknown);
  initTarget(unknown);
  noteD2d();
}

template <class Interface, class HookT, class Fn>
void attachMethod(IUnknown *unknown, size_t slot, HookT &hook, Fn detour) {
  detail::Com<Interface> object;
  if (FAILED(unknown->QueryInterface(IID_PPV_ARGS(&object.p))) || !object.p)
    return;
  auto vtable = *reinterpret_cast<void ***>(object.p);
  if (vtable && attach(hook, vtable[slot], detour))
    ++slotsTotal;
}

void hookFactory(IUnknown *unknown) {
  if (!unknown)
    return;
  detail::Com<ID2D1Factory> factory;
  if (FAILED(unknown->QueryInterface(IID_PPV_ARGS(&factory.p))) || !factory.p)
    return;
  auto vtable = *reinterpret_cast<void ***>(factory.p);
  if (vtable) {
    if (attach(createWicHook, vtable[slotFactoryWic], &detourCreateWic))
      ++slotsTotal;
    if (attach(createHwndHook, vtable[slotFactoryHwnd], &detourCreateHwnd))
      ++slotsTotal;
    if (attach(createDxgiHook, vtable[slotFactoryDxgi], &detourCreateDxgi))
      ++slotsTotal;
    if (attach(createDcHook, vtable[slotFactoryDc], &detourCreateDc))
      ++slotsTotal;
  }
  attachMethod<ID2D1Factory1>(unknown, factoryDeviceSlots[0],
                              createDeviceHooks[0],
                              &detourCreateDevice<0>);
  attachMethod<ID2D1Factory2>(unknown, factoryDeviceSlots[1],
                              createDeviceHooks[1],
                              &detourCreateDevice<1>);
  attachMethod<ID2D1Factory3>(unknown, factoryDeviceSlots[2],
                              createDeviceHooks[2],
                              &detourCreateDevice<2>);
  attachMethod<ID2D1Factory4>(unknown, factoryDeviceSlots[3],
                              createDeviceHooks[3],
                              &detourCreateDevice<3>);
  attachMethod<ID2D1Factory5>(unknown, factoryDeviceSlots[4],
                              createDeviceHooks[4],
                              &detourCreateDevice<4>);
  attachMethod<ID2D1Factory6>(unknown, factoryDeviceSlots[5],
                              createDeviceHooks[5],
                              &detourCreateDevice<5>);
  attachMethod<ID2D1Factory7>(unknown, factoryDeviceSlots[6],
                              createDeviceHooks[6],
                              &detourCreateDevice<6>);
  noteD2d();
}

void hookDevice(IUnknown *unknown) {
  if (!unknown)
    return;
  attachMethod<ID2D1Device>(unknown, deviceContextSlots[0],
                            createContextHooks[0],
                            &detourCreateContext<0>);
  attachMethod<ID2D1Device1>(unknown, deviceContextSlots[1],
                             createContextHooks[1],
                             &detourCreateContext<1>);
  attachMethod<ID2D1Device2>(unknown, deviceContextSlots[2],
                             createContextHooks[2],
                             &detourCreateContext<2>);
  attachMethod<ID2D1Device3>(unknown, deviceContextSlots[3],
                             createContextHooks[3],
                             &detourCreateContext<3>);
  attachMethod<ID2D1Device4>(unknown, deviceContextSlots[4],
                             createContextHooks[4],
                             &detourCreateContext<4>);
  attachMethod<ID2D1Device5>(unknown, deviceContextSlots[5],
                             createContextHooks[5],
                             &detourCreateContext<5>);
  attachMethod<ID2D1Device6>(unknown, deviceContextSlots[6],
                             createContextHooks[6],
                             &detourCreateContext<6>);
  noteD2d();
}

} // namespace

bool installD2D() {
  auto module = GetModuleHandleW(L"d2d1.dll");
  if (!module)
    module = LoadLibraryW(L"d2d1.dll");
  if (!module)
    return false;
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  detail::Com<IWICImagingFactory> wic;
  if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                              CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&wic.p))))
    return false;
  detail::Com<IWICBitmap> bitmap;
  if (FAILED(wic->CreateBitmap(8, 8, GUID_WICPixelFormat32bppPBGRA,
                               WICBitmapCacheOnLoad, &bitmap.p)))
    return false;
  detail::Com<ID2D1Factory> factory;
  if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                               __uuidof(ID2D1Factory), nullptr,
                               reinterpret_cast<void **>(&factory.p))))
    return false;
  detail::Com<ID2D1RenderTarget> target;
  auto properties = D2D1::RenderTargetProperties();
  if (SUCCEEDED(factory->CreateWicBitmapRenderTarget(bitmap.p, properties,
                                                     &target.p)) &&
      target.p) {
    auto vtable = *reinterpret_cast<void ***>(target.p);
    if (attachTargetSlots(0, vtable)) {
      groupUsed[0] = true;
    }
    // The WIC target also exposes ID2D1DeviceContext; patch its
    // DrawGlyphRun1 body as well.
    ensureGlyphRun1(target.p);
  }

  // A WARP D3D11 device is enough to obtain a real ID2D1DeviceContext
  // vtable; no GPU resource is kept after this function returns. Load it
  // dynamically so non-graphical processes do not gain a D3D11 import.
  using CreateD3D = HRESULT(WINAPI *)(
      IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
      const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **,
      D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
  auto d3dModule = LoadLibraryW(L"d3d11.dll");
  auto createD3D = d3dModule ? reinterpret_cast<CreateD3D>(
                                   GetProcAddress(d3dModule,
                                                  "D3D11CreateDevice"))
                             : nullptr;
  detail::Com<ID3D11Device> d3d;
  detail::Com<ID3D11DeviceContext> d3dContext;
  if (createD3D &&
      SUCCEEDED(createD3D(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                          D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                          D3D11_SDK_VERSION, &d3d.p, nullptr,
                          &d3dContext.p))) {
    detail::Com<IDXGIDevice> dxgi;
    if (SUCCEEDED(d3d->QueryInterface(IID_PPV_ARGS(&dxgi.p)))) {
      detail::Com<ID2D1Factory1> factory1;
      if (SUCCEEDED(D2D1CreateFactory(
              D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
              nullptr, reinterpret_cast<void **>(&factory1.p)))) {
        detail::Com<ID2D1Device> device;
        if (SUCCEEDED(factory1->CreateDevice(dxgi.p, &device.p)) &&
            device.p) {
          detail::Com<ID2D1DeviceContext> context;
          if (SUCCEEDED(device->CreateDeviceContext(
                  D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context.p)) &&
              context.p) {
            auto vtable = *reinterpret_cast<void ***>(context.p);
            if (attachTargetSlots(1, vtable)) {
              groupUsed[1] = true;
              contextReady = true;
            }
            ensureGlyphRun1(context.p);
          }
          // Propagate hooks from the device exactly like MacType's
          // HookDevice (CreateDeviceContext slots on every device version).
          hookDevice(device.p);
        }
      }
    }
  }

  // Propagate hooks from the factory exactly like MacType's HookFactory.
  hookFactory(factory.p);

  // Hook the exported entry points so factories / devices / contexts created
  // later (including in already-running apps) get the same treatment.
  auto constFactory = reinterpret_cast<CreateFactoryExportFn>(
      GetProcAddress(module, "D2D1CreateFactory"));
  auto constDevice = reinterpret_cast<CreateDeviceExportFn>(
      GetProcAddress(module, "D2D1CreateDevice"));
  auto constContext = reinterpret_cast<CreateContextExportFn>(
      GetProcAddress(module, "D2D1CreateDeviceContext"));
  if (constFactory &&
      createFactoryExport.install(
          reinterpret_cast<CreateFactoryExportFn>(
              followBranch(reinterpret_cast<void *>(constFactory))),
          detourCreateFactoryExport))
    ++slotsTotal;
  if (constDevice &&
      createDeviceExport.install(
          reinterpret_cast<CreateDeviceExportFn>(
              followBranch(reinterpret_cast<void *>(constDevice))),
          detourCreateDeviceExport))
    ++slotsTotal;
  if (constContext &&
      createContextExport.install(
          reinterpret_cast<CreateContextExportFn>(
              followBranch(reinterpret_cast<void *>(constContext))),
          detourCreateContextExport))
    ++slotsTotal;

  noteD2d();
  return slotsTotal > 0;
}
} // namespace yy::hook
