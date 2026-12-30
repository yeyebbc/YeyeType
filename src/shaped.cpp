// SPDX-License-Identifier: GPL-3.0-only
#include "raster.hpp"
#include <atomic>
#include <set>
namespace yy::detail {
namespace {
// This sink is used synchronously for one IDWriteTextLayout::Draw. DirectWrite
// owns shaping, bidi, fallback, line breaking, glyph advances and offsets.
class TextPainter final : public IDWriteTextRenderer {
  std::atomic<ULONG> refs{1};
  Canvas &canvas;
  RenderStats &stats;
  Raster raster;
  Com<IDWriteFactory4> factory;
  std::set<IDWriteFontFace *> used;
  // IDWriteTextLayout::Draw may return S_OK even if a previous callback failed.
  HRESULT fail(HRESULT hr) {
    if (SUCCEEDED(status))
      status = hr;
    return status;
  }
  template <class T>
  HRESULT decorate(float x, float y, const T *line, IUnknown *effect) {
    if (FAILED(status))
      return status;
    if (!line || effect ||
        line->flowDirection != DWRITE_FLOW_DIRECTION_TOP_TO_BOTTOM ||
        line->readingDirection > DWRITE_READING_DIRECTION_RIGHT_TO_LEFT)
      return fail(E_NOTIMPL);
    if (line->readingDirection == DWRITE_READING_DIRECTION_RIGHT_TO_LEFT)
      x -= line->width;
    auto top = y + line->offset;
    auto thickness = std::max(1.f / canvas.view.pixelsPerDip, line->thickness);
    canvas.brush->SetColor(D2D1::ColorF(canvas.view.foreground, 1.f));
    canvas.target->BeginDraw();
    canvas.target->FillRectangle({x, top, x + line->width, top + thickness},
                                 canvas.brush.p);
    auto hr = canvas.target->EndDraw();
    return FAILED(hr) ? fail(hr) : S_OK;
  }
  void native(float x, float y, DWRITE_MEASURING_MODE mode,
              const DWRITE_GLYPH_RUN &run) {
    canvas.brush->SetColor(D2D1::ColorF(canvas.view.foreground, 1.f));
    canvas.target->BeginDraw();
    canvas.target->DrawGlyphRun({x, y}, &run, canvas.brush.p, mode);
    ok(canvas.target->EndDraw());
    stats.nativeGlyphs += run.glyphCount;
  }
  bool drawColor(float x, float y, DWRITE_MEASURING_MODE mode,
                 const DWRITE_GLYPH_RUN &run,
                 const DWRITE_GLYPH_RUN_DESCRIPTION *description) {
    Com<IDWriteFontFace2> color;
    if (FAILED(run.fontFace->QueryInterface(IID_PPV_ARGS(&color.p))) ||
        !color->IsColorFont())
      return false;
    Com<IDWriteColorGlyphRunEnumerator> layers;
    auto hr = static_cast<IDWriteFactory2 *>(factory.p)->TranslateColorGlyphRun(
        x, y, &run, description, mode, nullptr, 0, &layers.p);
    if (hr == DWRITE_E_NOCOLOR)
      return false;
    ok(hr);
    for (;;) {
      BOOL more = FALSE;
      ok(layers->MoveNext(&more));
      if (!more)
        break;
      const DWRITE_COLOR_GLYPH_RUN *layer = nullptr;
      ok(layers->GetCurrentRun(&layer));
      auto ink = layer->runColor;
      if (layer->paletteIndex == 0xffff)
        ink = D2D1::ColorF(canvas.view.foreground, 1.f);
      canvas.brush->SetColor(ink);
      canvas.target->BeginDraw();
      canvas.target->DrawGlyphRun(
          {layer->baselineOriginX, layer->baselineOriginY}, &layer->glyphRun,
          canvas.brush.p, mode);
      ok(canvas.target->EndDraw());
    }
    stats.nativeGlyphs += run.glyphCount;
    stats.colorGlyphs += run.glyphCount;
    return true;
  }

public:
  HRESULT status = S_OK;
  TextPainter(const Ini &ini, Canvas &c, RenderStats &s)
      : canvas(c), stats(s), raster(ini, c.view.foreground) {
    ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                           __uuidof(IDWriteFactory4), (IUnknown **)&factory.p));
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **pp) override {
    if (!pp)
      return E_POINTER;
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IDWritePixelSnapping) ||
        iid == __uuidof(IDWriteTextRenderer)) {
      *pp = static_cast<IDWriteTextRenderer *>(this);
      AddRef();
      return S_OK;
    }
    *pp = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = --refs;
    if (!n)
      delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void *,
                                                    BOOL *disabled) override {
    if (!disabled)
      return E_POINTER;
    *disabled = FALSE;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE
  GetCurrentTransform(void *, DWRITE_MATRIX *matrix) override {
    if (!matrix)
      return E_POINTER;
    *matrix = {1, 0, 0, 1, 0, 0};
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void *, FLOAT *scale) override {
    if (!scale)
      return E_POINTER;
    *scale = canvas.view.pixelsPerDip;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE DrawGlyphRun(
      void *, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode,
      const DWRITE_GLYPH_RUN *run, const DWRITE_GLYPH_RUN_DESCRIPTION *desc,
      IUnknown *effect) override try {
    if (FAILED(status))
      return status;
    if (!run || !run->fontFace || !run->glyphIndices || effect ||
        run->isSideways)
      return fail(E_NOTIMPL);
    if (!run->glyphCount)
      return S_OK;
    if (drawColor(x, y, mode, *run, desc))
      return S_OK;
    const float scale = canvas.view.pixelsPerDip;
    auto face = raster.face(run->fontFace, run->fontEmSize * scale);
    if (!face) {
      native(x, y, mode, *run);
      return S_OK;
    }
    used.insert(run->fontFace);
    stats.faces = unsigned(used.size());
    std::vector<D2D1_POINT_2F> points(run->glyphCount);
    // Keep fractional and RTL origins. No independent FreeType kerning pass.
    ok(factory->ComputeGlyphOrigins(run, mode, {x, y}, nullptr, points.data()));
    Com<IWICBitmapLock> lock;
    ok(canvas.bitmap->Lock(nullptr, WICBitmapLockRead | WICBitmapLockWrite,
                           &lock.p));
    Pixels pixels{nullptr, canvas.view.width, canvas.view.height, 0};
    UINT bytes = 0;
    ok(lock->GetStride(&pixels.pitch));
    ok(lock->GetDataPointer(&bytes, &pixels.data));
    if (pixels.pitch < UINT(pixels.width) * 4 ||
        bytes < size_t(pixels.pitch) * (pixels.height - 1) +
                    size_t(pixels.width) * 4)
      return fail(E_FAIL);
    if (!raster.run(pixels, *face, run->glyphIndices, points.data(),
                    run->glyphCount, scale, stats))
      return fail(E_FAIL);
    return S_OK;
  } catch (const std::bad_alloc &) {
    return fail(E_OUTOFMEMORY);
  } catch (...) {
    return fail(E_FAIL);
  }

  HRESULT STDMETHODCALLTYPE DrawUnderline(void *, FLOAT x, FLOAT y,
                                          const DWRITE_UNDERLINE *line,
                                          IUnknown *effect) override {
    return decorate(x, y, line, effect);
  }
  HRESULT STDMETHODCALLTYPE DrawStrikethrough(void *, FLOAT x, FLOAT y,
                                              const DWRITE_STRIKETHROUGH *line,
                                              IUnknown *effect) override {
    return decorate(x, y, line, effect);
  }
  HRESULT STDMETHODCALLTYPE DrawInlineObject(void *, FLOAT, FLOAT,
                                             IDWriteInlineObject *, BOOL, BOOL,
                                             IUnknown *) override {
    return fail(E_NOTIMPL);
  }
};
} // namespace
bool drawShaped(const Ini &ini, IDWriteTextLayout &layout, Canvas &canvas,
                RenderStats &stats) {
  if (layout.GetReadingDirection() > DWRITE_READING_DIRECTION_RIGHT_TO_LEFT ||
      layout.GetFlowDirection() != DWRITE_FLOW_DIRECTION_TOP_TO_BOTTOM)
    return false;
  Com<TextPainter> painter;
  painter.p = new TextPainter(ini, canvas, stats);
  canvas.clear();
  auto result = layout.Draw(nullptr, painter.p, canvas.view.x, canvas.view.y);
  if (result == E_OUTOFMEMORY || painter->status == E_OUTOFMEMORY)
    throw std::bad_alloc();
  return SUCCEEDED(result) && SUCCEEDED(painter->status);
}
} // namespace yy::detail
