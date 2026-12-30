// SPDX-License-Identifier: GPL-3.0-only
// GDI hooks mirroring MacType 05052e8 hooklist.h / override.cpp:
//   text output (ExtTextOutW/A, TextOutW/A), font creation and substitution
//   (CreateFontIndirectW/ExW, CreateFontW), name-table hiding (GetObjectW/A,
//   GetTextFaceW/A/AliasW, GetFontData), glyph metrics clip-box fix
//   (GetGlyphOutlineW/A), default GUI font substitution (GetStockObject),
//   path recording (BeginPath/EndPath/AbortPath), dynamic font removal
//   (RemoveFontResourceExW) and DC relation tracking (CreateCompatibleDC,
//   DeleteDC, GetDC, ReleaseDC).
// Text output is redirected to the same FreeType rasterizer used by the
// in-app preview; surrounding pixels are read back first so LCD subpixel
// blending uses the real background.
#include "hook_core.hpp"
#include "font_options.hpp"
#include "graphics.hpp"
#include "raster.hpp"
#include <cstring>
#include <cmath>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yy::hook {
namespace {
using ExtTextOutWFn = decltype(&ExtTextOutW);
using ExtTextOutAFn = decltype(&ExtTextOutA);
using TextOutWFn = decltype(&TextOutW);
using TextOutAFn = decltype(&TextOutA);
using CreateIndirectFn = decltype(&CreateFontIndirectW);
using CreateIndirectExFn = decltype(&CreateFontIndirectExW);
using CreateFontFn = decltype(&CreateFontW);
using GetObjectWFn = decltype(&GetObjectW);
using GetObjectAFn = decltype(&GetObjectA);
using GetTextFaceWFn = decltype(&GetTextFaceW);
using GetTextFaceAFn = decltype(&GetTextFaceA);
using GetTextFaceAliasFn = int(WINAPI *)(HDC, int, LPWSTR);
using DeleteObjectFn = decltype(&DeleteObject);
using GetGlyphOutlineFn = decltype(&GetGlyphOutlineW);
using RemoveFontResourceExHookFn = decltype(&RemoveFontResourceExW);
using GetStockObjectFn = decltype(&GetStockObject);
using PathFn = decltype(&BeginPath);
using GetFontDataFn = decltype(&GetFontData);
using CreateCompatibleDCFn = decltype(&CreateCompatibleDC);
using DeleteDCFn = decltype(&DeleteDC);
using GetDCFn = decltype(&GetDC);
using ReleaseDCFn = decltype(&ReleaseDC);

Hook<ExtTextOutWFn> extTextOut;
Hook<ExtTextOutAFn> extTextOutA;
Hook<TextOutWFn> textOut;
Hook<TextOutAFn> textOutA;
Hook<CreateIndirectFn> createIndirect;
Hook<CreateIndirectExFn> createIndirectEx;
Hook<CreateFontFn> createFont;
Hook<GetObjectWFn> getObjectW;
Hook<GetObjectAFn> getObjectA;
Hook<GetTextFaceWFn> getTextFaceW;
Hook<GetTextFaceAFn> getTextFaceA;
Hook<GetTextFaceAliasFn> getTextFaceAliasW;
Hook<DeleteObjectFn> deleteObjectHook;
Hook<GetGlyphOutlineFn> getGlyphOutlineW;
Hook<GetGlyphOutlineFn> getGlyphOutlineA;
Hook<RemoveFontResourceExHookFn> removeFontResourceExW;
Hook<GetStockObjectFn> getStockObjectHook;
Hook<PathFn> beginPathHook;
Hook<PathFn> endPathHook;
Hook<PathFn> abortPathHook;
Hook<GetFontDataFn> getFontDataHook;
using NtExtTextOutFn = LONG(WINAPI *)(HDC, int, int, UINT, const RECT *,
                                      LPCWSTR, UINT, const INT *, DWORD);

Hook<CreateCompatibleDCFn> createCompatibleDcHook;
Hook<DeleteDCFn> deleteDcHook;
Hook<GetDCFn> getDcHook;
Hook<ReleaseDCFn> releaseDcHook;

// All GDI text output (including user32!DrawTextW, which on ARM64 reaches the
// kernel without passing through gdi32!ExtTextOutW) ends in win32u's
// NtGdiExtTextOutW syscall stub. Patching that stub's `svc` instruction to a
// nearby relay lets the FreeType renderer see every run.
NtExtTextOutFn rawNtExtTextOut = nullptr;
std::atomic<bool> ntTextHooked{false};
// True while this thread is inside the FreeType renderer (or any hooked text
// entry). Nested GDI text output must bypass the detours or the exclusive
// profile lock would be taken twice on the same thread.
thread_local int textHookDepth = 0;
struct TextScope {
  bool owner;
  TextScope() : owner(textHookDepth == 0) {
    if (owner)
      textHookDepth = 1;
  }
  ~TextScope() {
    if (owner)
      textHookDepth = 0;
  }
};

LONG WINAPI detourNtExtTextOut(HDC dc, int x, int y, UINT options,
                               const RECT *clip, LPCWSTR text, UINT count,
                               const INT *dx, DWORD codePage);

template <class Fn> Fn entry(HMODULE module, const char *name) {
  return module ? reinterpret_cast<Fn>(GetProcAddress(module, name)) : nullptr;
}

// What MacType's FontCache remembers about a substituted HFONT.
struct Aux {
  SRWLOCK lock = SRWLOCK_INIT;
  std::unordered_map<HFONT, S> faces; // substituted handle -> requested face
  std::unordered_set<HDC> paths;      // DCs between BeginPath and EndPath
  std::unordered_map<HDC, HDC> source; // memory DC -> source DC
  std::unordered_map<HDC, HWND> window;
  std::unordered_map<HDC, int> refs;
};
Aux &aux() {
  static Aux a;
  return a;
}
std::atomic<HFONT> alterGuiFont{nullptr};

void rememberFace(HFONT font, const S &requested) {
  if (!font || requested.empty())
    return;
  auto &a = aux();
  AcquireSRWLockExclusive(&a.lock);
  if (a.faces.size() >= 4096)
    a.faces.clear();
  a.faces[font] = requested;
  ReleaseSRWLockExclusive(&a.lock);
}
S cachedFace(HFONT font) {
  if (!font)
    return {};
  auto &a = aux();
  AcquireSRWLockShared(&a.lock);
  auto it = a.faces.find(font);
  S out = it == a.faces.end() ? S{} : it->second;
  ReleaseSRWLockShared(&a.lock);
  return out;
}
void forgetFace(HFONT font) {
  if (!font)
    return;
  auto &a = aux();
  AcquireSRWLockExclusive(&a.lock);
  a.faces.erase(font);
  ReleaseSRWLockExclusive(&a.lock);
}
bool inPath(HDC dc) {
  auto &a = aux();
  AcquireSRWLockShared(&a.lock);
  bool yes = a.paths.contains(dc);
  ReleaseSRWLockShared(&a.lock);
  return yes;
}
void setPath(HDC dc, bool on) {
  auto &a = aux();
  AcquireSRWLockExclusive(&a.lock);
  if (on)
    a.paths.insert(dc);
  else
    a.paths.erase(dc);
  ReleaseSRWLockExclusive(&a.lock);
}
HFONT currentFont(HDC dc) {
  HFONT f = (HFONT)GetCurrentObject(dc, OBJ_FONT);
  if (!f && getStockObjectHook.original)
    f = (HFONT)getStockObjectHook.original(SYSTEM_FONT);
  return f;
}
HWND activeWindow() {
  HWND active = GetForegroundWindow();
  if (active) {
    DWORD pid = 0;
    GetWindowThreadProcessId(active, &pid);
    if (pid == GetCurrentProcessId())
      return active;
  }
  active = nullptr;
  EnumThreadWindows(
      GetCurrentThreadId(),
      [](HWND hwnd, LPARAM param) -> BOOL {
        *reinterpret_cast<HWND *>(param) = hwnd;
        return FALSE;
      },
      reinterpret_cast<LPARAM>(&active));
  return active;
}
} // namespace

S substituteFaceName(const Ini &profile, const S &face) {
  if (!active.load(std::memory_order_acquire) ||
      client.decision.action == Action::NoSub)
    return {};
  auto mapped = font::substitute(profile, face);
  return key(mapped) == key(face) ? S{} : mapped;
}

namespace {
S substituteFace(const Ini &profile, const S &face) {
  return substituteFaceName(profile, face);
}


// Returns true when the detour handled the call (including an empty clip).
bool paint(HDC dc, int x, int y, UINT options, const RECT *clip,
           LPCWSTR text, UINT count, const INT *dx) noexcept {
  Guard guard;
  try {
    if (!active.load(std::memory_order_acquire) || !client.active || !dc ||
        !text || !count || count > 2048)
      return false;
    if (inPath(dc) || (options & (ETO_RTLREADING | ETO_PDY)))
      return false;
    const UINT align = GetTextAlign(dc);
    if ((align & TA_UPDATECP) || (align & TA_RTLREADING) ||
        GetMapMode(dc) != MM_TEXT)
      return false;
    // DirectUI shell views (the Windows 11 File Explorer file list) draw
    // text on a GM_ADVANCED DC whose world transform only translates an
    // item-local rendering surface, while emitting ETO_GLYPH_INDEX runs.
    // Accept an identity linear part and apply the translation to device
    // pixels; scaled, rotated or sheared transforms still fall back to GDI.
    const bool advanced = GetGraphicsMode(dc) == GM_ADVANCED;
    XFORM world{};
    int offX = 0, offY = 0;
    if (advanced) {
      if (!GetWorldTransform(dc, &world))
        return false;
      const bool linearIdentity =
          world.eM11 > 0.9999f && world.eM11 < 1.0001f &&
          world.eM22 > 0.9999f && world.eM22 < 1.0001f &&
          world.eM12 > -0.0001f && world.eM12 < 0.0001f &&
          world.eM21 > -0.0001f && world.eM21 < 0.0001f;
      if (!linearIdentity || world.eDx < -100000.f || world.eDx > 100000.f ||
          world.eDy < -100000.f || world.eDy > 100000.f)
        return false;
      offX = int(std::lround(world.eDx));
      offY = int(std::lround(world.eDy));
    }
    // BitBlt source and SetDIBitsToDevice destination coordinates pass
    // through the DC world transform; reset it while touching device pixels.
    struct WorldIdentity {
      HDC dc;
      bool active;
      XFORM saved;
      WorldIdentity(HDC d, bool a, const XFORM &xf)
          : dc(d), active(a), saved(xf) {
        if (active) {
          XFORM identity{1.f, 0.f, 0.f, 1.f, 0.f, 0.f};
          SetWorldTransform(dc, &identity);
        }
      }
      ~WorldIdentity() {
        if (active)
          SetWorldTransform(dc, &saved);
      }
    };
    if (GetDeviceCaps(dc, TECHNOLOGY) != DT_RASDISPLAY ||
        GetDeviceCaps(dc, BITSPIXEL) < 16 || GetDeviceCaps(dc, PLANES) != 1)
      return false;
    LOGFONTW lf{};
    if (!GetObjectW(GetCurrentObject(dc, OBJ_FONT), sizeof lf, &lf) ||
        lf.lfEscapement || lf.lfOrientation)
      return false;
    TEXTMETRICW tm{};
    if (!GetTextMetricsW(dc, &tm) || tm.tmHeight <= 0)
      return false;
    // ETO_GLYPH_INDEX runs (user32 DrawText / Uniscribe shaping) already hold
    // glyph indices; plain runs are mapped through the DC font.
    const bool indexed = (options & ETO_GLYPH_INDEX) != 0;
    std::vector<WORD> ids(count);
    if (indexed) {
      for (UINT i = 0; i < count; ++i)
        ids[i] = WORD(text[i]);
    } else if (GetGlyphIndicesW(dc, text, int(count), ids.data(),
                                GGI_MARK_NONEXISTING_GLYPHS) != int(count) ||
               std::find(ids.begin(), ids.end(), 0xffff) != ids.end()) {
      return false;
    }
    SIZE extent{};
    std::vector<int> ends(count);
    if (!dx && !GetTextExtentExPointI(dc, ids.data(), int(count), 0, nullptr,
                                      ends.data(), &extent))
      return false;
    long long width = extent.cx;
    if (dx) {
      width = 0;
      for (UINT i = 0; i < count; ++i)
        width += dx[i];
    }
    if (width <= 0 || width > 16000)
      return false;
    if ((align & 7) == TA_CENTER)
      x -= int(width / 2);
    else if ((align & 7) == TA_RIGHT)
      x -= int(width);
    int baseline = y;
    if ((align & TA_BASELINE) == TA_BASELINE)
      baseline = y;
    else if ((align & TA_BASELINE) == TA_BOTTOM)
      baseline = y - tm.tmDescent;
    else
      baseline = y + tm.tmAscent;

    // World transforms only translate (checked above), so shift the origin to
    // device pixels and keep logical coordinates aside for GDI-side calls.
    const int devX = x + offX;
    const int devBaseline = baseline + offY;
    const unsigned ink = font::swapRB(GetTextColor(dc));
    auto pair = font::ShadowPair::parse(client.profile.get(L"General", L"Shadow"));
    int pad = 4 + (pair ? std::max(std::abs(pair->x), std::abs(pair->y)) : 0);
    if (pad > 64)
      return false;
    pad = std::max(pad, 4);
    RECT devClip{};
    const RECT *deviceClip = nullptr;
    if (clip) {
      devClip = *clip;
      OffsetRect(&devClip, offX, offY);
      deviceClip = &devClip;
    }
    RECT bounds{devX - pad, devBaseline - tm.tmAscent - pad,
                devX + int(width) + pad, devBaseline + tm.tmDescent + pad};
    if ((options & ETO_CLIPPED) && deviceClip) {
      RECT intersection{};
      if (!IntersectRect(&intersection, &bounds, deviceClip))
        return true;
      bounds = intersection;
    }
    const int w = bounds.right - bounds.left, h = bounds.bottom - bounds.top;
    if (w < 1 || h < 1 || w > 16384 || h > 2048)
      return false;

    // Opaque background is painted by GDI itself, then read back below. GDI
    // maps x/y and the clip rectangle through the world transform itself.
    if ((options & ETO_OPAQUE) && clip) {
      const UINT opaque = ETO_OPAQUE | (options & ETO_CLIPPED);
      if (rawNtExtTextOut)
        rawNtExtTextOut(dc, x, y, opaque, clip, nullptr, 0, nullptr, 0);
      else if (extTextOut.installed)
        extTextOut.original(dc, x, y, opaque, clip, nullptr, 0, nullptr);
    }

    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof b;
    b.biWidth = w;
    b.biHeight = -h;
    b.biPlanes = 1;
    b.biBitCount = 32;
    b.biCompression = BI_RGB;
    detail::Com<IDWriteFactory> factory;
    detail::Com<IDWriteGdiInterop> interop;
    detail::Com<IDWriteFontFace> face;
    HDC mem = CreateCompatibleDC(dc);
    if (!mem)
      return false;
    void *bits = nullptr;
    HBITMAP dib = CreateDIBSection(mem, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
      if (dib)
        DeleteObject(dib);
      DeleteDC(mem);
      return false;
    }
    struct Surface {
      HDC dc;
      HBITMAP bitmap, old;
      ~Surface() {
        SelectObject(dc, old);
        DeleteObject(bitmap);
        DeleteDC(dc);
      }
    } surface{mem, dib, (HBITMAP)SelectObject(mem, dib)};
    bool copied = false;
    {
      WorldIdentity identity{dc, advanced, world};
      copied = BitBlt(surface.dc, 0, 0, w, h, dc, bounds.left, bounds.top,
                      SRCCOPY) != 0;
    }
    if (!copied)
      return false;
    Image image(w, h);
    std::memcpy(image.pixels.data(), bits, image.pixels.size() * 4);
    if (GetBkMode(dc) == OPAQUE) {
      // GDI's opaque mode paints the text box, not the padded glyph bounds.
      const int left = devX - bounds.left;
      const int first = devBaseline - tm.tmAscent - bounds.top;
      const int last = devBaseline + tm.tmDescent - bounds.top;
      const unsigned paper = font::swapRB(GetBkColor(dc)) & 0x00ffffffu;
      for (int row = std::max(0, first); row < std::min(h, last); ++row)
        for (int col = std::max(0, left);
             col < std::min(w, left + int(width)); ++col) {
          unsigned &px = image.pixels[size_t(row) * w + col];
          px = (px & 0xff000000u) | paper;
        }
    }

    detail::ok(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                   __uuidof(IDWriteFactory),
                                   (IUnknown **)&factory.p));
    detail::ok(factory->GetGdiInterop(&interop.p));
    if (FAILED(interop->CreateFontFaceFromHdc(dc, &face.p)))
      return false;
    const int px = std::max(1, std::abs(int(lf.lfHeight ? lf.lfHeight
                                                       : tm.tmHeight)));
    if (px > 256)
      return false;
    auto *raster = cachedRaster(client.profile, ink);
    auto *ft = raster->face(face.p, float(px));
    if (!ft)
      return false;
    std::vector<D2D1_POINT_2F> points(count);
    float correction = 0;
    int cursor = 0;
    for (UINT i = 0; i < count; ++i) {
      if (i && !dx)
        correction += raster->kern(*ft, ids[i - 1], ids[i]);
      float advance = dx ? float(cursor) : float(i ? ends[i - 1] : 0);
      points[i] = {float(devX - bounds.left) + advance + correction,
                   float(devBaseline - bounds.top)};
      if (dx)
        cursor += dx[i];
    }
    detail::Pixels pixels{(BYTE *)image.pixels.data(), w, h, UINT(w * 4)};
    RenderStats stats{};
    if (!raster->run(pixels, *ft, ids.data(), points.data(), ids.size(), 1.f,
                    stats) ||
        !stats.freeTypeGlyphs)
      return false;
    std::memcpy(bits, image.pixels.data(), image.pixels.size() * 4);
    GdiFlush();
    bool wrote = false;
    {
      WorldIdentity identity{dc, advanced, world};
      wrote = SetDIBitsToDevice(dc, bounds.left, bounds.top, w, h, 0, 0, 0, h,
                                bits, &info, DIB_RGB_COLORS) > 0;
    }
    if (!wrote)
      return false;
    if (state && state->magic == inject::stateMagic)
      InterlockedExchangeAdd64(&state->glyphs, stats.freeTypeGlyphs);
    return true;
  } catch (...) {
    return false;
  }
}

BOOL WINAPI detourExtTextOut(HDC dc, int x, int y, UINT options,
                            const RECT *clip, LPCWSTR text, UINT count,
                            const INT *dx) {
  if (textHookDepth || !active.load(std::memory_order_acquire))
    return extTextOut.original(dc, x, y, options, clip, text, count, dx);
  TextScope scope;
  if (paint(dc, x, y, options, clip, text, count, dx))
    return TRUE;
  return extTextOut.original(dc, x, y, options, clip, text, count, dx);
}
BOOL WINAPI detourTextOut(HDC dc, int x, int y, LPCWSTR text, int count) {
  if (count < 0 || count > 2048 || textHookDepth ||
      !active.load(std::memory_order_acquire))
    return textOut.original(dc, x, y, text, count);
  TextScope scope;
  if (paint(dc, x, y, 0, nullptr, text, UINT(count), nullptr))
    return TRUE;
  return textOut.original(dc, x, y, text, count);
}

void ansiDxToUnicodeDx(LPCSTR text, int bytes, const int *dxA, int *dxW,
                       UINT acp) {
  LPCSTR end = text + bytes;
  while (text < end) {
    *dxW = *dxA++;
    if (IsDBCSLeadByteEx(acp, BYTE(*text))) {
      *dxW += *dxA++;
      ++text;
    }
    ++dxW;
    ++text;
  }
}

BOOL WINAPI detourExtTextOutA(HDC dc, int x, int y, UINT options,
                             const RECT *clip, LPCSTR text, UINT count,
                             const INT *dx) {
  if (textHookDepth || !active.load(std::memory_order_acquire) || !dc ||
      !text || !count || count > 2048 || (options & ETO_GLYPH_INDEX))
    return extTextOutA.original(dc, x, y, options, clip, text, count, dx);
  const UINT acp = CP_ACP;
  const int chars = MultiByteToWideChar(acp, 0, text, int(count), nullptr, 0);
  if (chars <= 0)
    return extTextOutA.original(dc, x, y, options, clip, text, count, dx);
  try {
    S wide(size_t(chars), L'\0');
    if (!MultiByteToWideChar(acp, 0, text, int(count), wide.data(), chars))
      return extTextOutA.original(dc, x, y, options, clip, text, count, dx);
    std::vector<int> mapped;
    const INT *wideDx = dx;
    if (dx) {
      mapped.assign(size_t(chars), 0);
      ansiDxToUnicodeDx(text, int(count), dx, mapped.data(), acp);
      wideDx = mapped.data();
    }
    return detourExtTextOut(dc, x, y, options, clip, wide.c_str(),
                            UINT(chars), wideDx);
  } catch (...) {
    return extTextOutA.original(dc, x, y, options, clip, text, count, dx);
  }
}

BOOL WINAPI detourTextOutA(HDC dc, int x, int y, LPCSTR text, int count) {
  if (textHookDepth || !text || count == 0)
    return textOutA.original(dc, x, y, text, count);
  if (count < 0)
    count = int(strlen(text));
  if (count <= 0)
    return textOutA.original(dc, x, y, text, count);
  return detourExtTextOutA(dc, x, y, 0, nullptr, text, UINT(count), nullptr);
}

HFONT WINAPI detourCreateIndirect(const LOGFONTW *source) {
  if (!source || !active.load(std::memory_order_acquire))
    return createIndirect.original(source);
  LOGFONTW copy = *source;
  if (copy.lfClipPrecision == 0xA8) { // MacType's internal engine font marker
    copy.lfClipPrecision = 0;
    return createIndirect.original(&copy);
  }
  S replacement;
  {
    Guard guard;
    if (client.active)
      replacement = substituteFace(client.profile, source->lfFaceName);
  }
  if (!replacement.empty())
    wcsncpy_s(copy.lfFaceName, replacement.c_str(), _TRUNCATE);
  HFONT created = createIndirect.original(replacement.empty() ? source : &copy);
  if (created && !replacement.empty())
    rememberFace(created, source->lfFaceName);
  return created;
}
HFONT WINAPI detourCreateIndirectEx(const ENUMLOGFONTEXDVW *source) {
  if (!source || !active.load(std::memory_order_acquire))
    return createIndirectEx.original(source);
  if (source->elfEnumLogfontEx.elfLogFont.lfClipPrecision == 0xA8) {
    ENUMLOGFONTEXDVW copy = *source;
    copy.elfEnumLogfontEx.elfLogFont.lfClipPrecision = 0;
    return createIndirectEx.original(&copy);
  }
  S replacement;
  {
    Guard guard;
    if (client.active)
      replacement = substituteFace(
          client.profile, source->elfEnumLogfontEx.elfLogFont.lfFaceName);
  }
  if (replacement.empty())
    return createIndirectEx.original(source);
  ENUMLOGFONTEXDVW copy = *source;
  wcsncpy_s(copy.elfEnumLogfontEx.elfLogFont.lfFaceName, replacement.c_str(),
            _TRUNCATE);
  HFONT created = createIndirectEx.original(&copy);
  if (created)
    rememberFace(created, source->elfEnumLogfontEx.elfLogFont.lfFaceName);
  return created;
}
HFONT WINAPI detourCreateFont(int h, int w, int esc, int orient, int weight,
                              DWORD italic, DWORD underline, DWORD strike,
                              DWORD charset, DWORD out, DWORD clip,
                              DWORD quality, DWORD pitch, LPCWSTR face) {
  if (!face || !active.load(std::memory_order_acquire))
    return createFont.original(h, w, esc, orient, weight, italic, underline,
                               strike, charset, out, clip, quality, pitch,
                               face);
  S replacement;
  {
    Guard guard;
    if (client.active)
      replacement = substituteFace(client.profile, face);
  }
  HFONT created = createFont.original(
      h, w, esc, orient, weight, italic, underline, strike, charset, out, clip,
      quality, pitch, replacement.empty() ? face : replacement.c_str());
  if (created && !replacement.empty())
    rememberFace(created, face);
  return created;
}

int WINAPI detourGetObjectW(HANDLE h, int c, LPVOID pv) {
  int ret = getObjectW.original(h, c, pv);
  if (pv && ret == int(sizeof(LOGFONTW))) {
    S requested = cachedFace((HFONT)h);
    if (!requested.empty())
      wcsncpy_s(reinterpret_cast<LOGFONTW *>(pv)->lfFaceName,
                requested.c_str(), _TRUNCATE);
  }
  return ret;
}
int WINAPI detourGetObjectA(HANDLE h, int c, LPVOID pv) {
  int ret = getObjectA.original(h, c, pv);
  if (pv && ret == int(sizeof(LOGFONTA))) {
    S requested = cachedFace((HFONT)h);
    if (!requested.empty()) {
      char name[LF_FACESIZE]{};
      if (WideCharToMultiByte(CP_ACP, 0, requested.c_str(), -1, name,
                              sizeof name, nullptr, nullptr) > 0)
        strncpy_s(reinterpret_cast<LOGFONTA *>(pv)->lfFaceName, name,
                  _TRUNCATE);
    }
  }
  return ret;
}

int WINAPI detourGetTextFaceW(HDC dc, int c, LPWSTR name) {
  int ret = getTextFaceW.original(dc, c, name);
  S requested = cachedFace(currentFont(dc));
  if (!requested.empty()) {
    if (name && c > 0) {
      const size_t len = std::min<size_t>(LF_FACESIZE, size_t(c));
      wcsncpy_s(name, len, requested.c_str(), _TRUNCATE);
      ret = int(requested.size() >= len ? len : requested.size() + 1);
    } else {
      ret = int(std::min<size_t>(LF_FACESIZE, requested.size() + 1));
    }
  }
  return ret;
}
int WINAPI detourGetTextFaceA(HDC dc, int c, LPSTR name) {
  int ret = getTextFaceA.original(dc, c, name);
  S requested = cachedFace(currentFont(dc));
  if (!requested.empty()) {
    char converted[LF_FACESIZE * 2 + 1]{};
    int len = WideCharToMultiByte(CP_ACP, 0, requested.c_str(), -1, converted,
                                  int(sizeof converted), nullptr, nullptr);
    if (len > 0) {
      --len; // characters excluding terminator
      if (name && c > 0) {
        const size_t limit =
            std::min<size_t>(LF_FACESIZE, std::max(1, c));
        strncpy_s(name, limit, converted, _TRUNCATE);
      }
      ret = len + 1;
    }
  }
  return ret;
}
int WINAPI detourGetTextFaceAlias(HDC dc, int c, LPWSTR name) {
  int ret = getTextFaceAliasW.original(dc, c, name);
  S requested = cachedFace(currentFont(dc));
  if (!requested.empty()) {
    if (name) {
      wcsncpy_s(name, LF_FACESIZE, requested.c_str(), _TRUNCATE);
      ret = int(requested.size()) + 1;
    } else {
      ret = int(requested.size()) + 1;
    }
  }
  return ret;
}

BOOL WINAPI detourDeleteObject(HGDIOBJ object) {
  if (object && (HFONT)object == alterGuiFont.load())
    return TRUE;
  BOOL result = deleteObjectHook.original(object);
  if (result)
    forgetFace((HFONT)object);
  return result;
}

HGDIOBJ WINAPI detourGetStockObject(int index) {
  if (index == DEFAULT_GUI_FONT && active.load(std::memory_order_acquire)) {
    HFONT existing = alterGuiFont.load(std::memory_order_acquire);
    if (!existing && getStockObjectHook.original &&
        createIndirect.original) {
      Ini profile;
      bool on = false;
      {
        Guard guard;
        on = client.active;
        if (on)
          profile = client.profile;
      }
      if (on) {
        LOGFONTW lf{};
        HGDIOBJ stock = getStockObjectHook.original(DEFAULT_GUI_FONT);
        if (stock && getObjectW.original &&
            getObjectW.original(stock, sizeof lf, &lf)) {
          S replacement = substituteFace(profile, lf.lfFaceName);
          if (!replacement.empty()) {
            wcsncpy_s(lf.lfFaceName, replacement.c_str(), _TRUNCATE);
            HFONT created = createIndirect.original(&lf);
            if (created) {
              HFONT expected = nullptr;
              if (alterGuiFont.compare_exchange_strong(expected, created))
                existing = created;
              else {
                if (deleteObjectHook.original)
                  deleteObjectHook.original(created);
                existing = expected;
              }
            }
          }
        }
      }
    }
    if (existing)
      return existing;
  }
  return getStockObjectHook.original(index);
}

void fixClipBox(HDC dc, UINT format, LPGLYPHMETRICS metrics) {
  if (!metrics)
    return;
  if (format & (GGO_BITMAP | GGO_GRAY2_BITMAP | GGO_GRAY4_BITMAP |
                GGO_GRAY8_BITMAP | GGO_NATIVE))
    return;
  bool enabled = false;
  {
    Guard guard;
    enabled = client.active &&
              client.profile.number(L"Experimental", L"ClipBoxFix", 1) != 0;
  }
  if (!enabled)
    return;
  int dpi = GetDpiForSystem();
  if (!dpi)
    dpi = 96;
  const int n = int(std::floor(1.5 * dpi / 96.0));
  if (!n)
    return;
  int deltaY = n, deltaBlackY = n;
  TEXTMETRICW tm{};
  if (!GetTextMetricsW(dc, &tm))
    return;
  if (metrics->gmptGlyphOrigin.y < tm.tmAscent) {
    if (metrics->gmptGlyphOrigin.y + deltaY > tm.tmAscent)
      deltaY = tm.tmAscent - metrics->gmptGlyphOrigin.y;
  } else {
    deltaY = 0;
  }
  metrics->gmptGlyphOrigin.y += deltaY;
  metrics->gmBlackBoxY += deltaY;
  if (tm.tmAscent - metrics->gmptGlyphOrigin.y + metrics->gmBlackBoxY - 1 <
      tm.tmHeight) {
    if (tm.tmAscent - metrics->gmptGlyphOrigin.y + metrics->gmBlackBoxY + 1 +
            deltaBlackY >
        tm.tmHeight)
      metrics->gmBlackBoxY =
          tm.tmHeight - tm.tmAscent + metrics->gmptGlyphOrigin.y + 1;
    else
      metrics->gmBlackBoxY += deltaY;
  }
}
DWORD WINAPI detourGetGlyphOutlineW(HDC dc, UINT ch, UINT format,
                                    LPGLYPHMETRICS metrics, DWORD size,
                                    LPVOID buffer, const MAT2 *mat) {
  DWORD ret = getGlyphOutlineW.original(dc, ch, format, metrics, size, buffer,
                                        mat);
  if ((!size || !buffer) && active.load(std::memory_order_acquire))
    fixClipBox(dc, format, metrics);
  return ret;
}
DWORD WINAPI detourGetGlyphOutlineA(HDC dc, UINT ch, UINT format,
                                    LPGLYPHMETRICS metrics, DWORD size,
                                    LPVOID buffer, const MAT2 *mat) {
  DWORD ret = getGlyphOutlineA.original(dc, ch, format, metrics, size, buffer,
                                        mat);
  if ((!size || !buffer) && active.load(std::memory_order_acquire))
    fixClipBox(dc, format, metrics);
  return ret;
}

BOOL WINAPI detourRemoveFontResourceEx(LPCWSTR name, DWORD flags, PVOID rsv) {
  // Drop every thread's cached FreeType face before Windows unloads the file.
  fontEpoch.fetch_add(1, std::memory_order_acq_rel);
  BOOL ret = removeFontResourceExW.original(name, flags, rsv);
  fontEpoch.fetch_add(1, std::memory_order_acq_rel);
  return ret;
}

DWORD WINAPI detourGetFontData(HDC dc, DWORD table, DWORD offset, PVOID buffer,
                               DWORD size) {
  if (table == 0x656d616e) { // "name": hide the substituted font
    S requested = cachedFace(currentFont(dc));
    if (!requested.empty() && getObjectW.original &&
        createIndirect.original && createCompatibleDcHook.original &&
        deleteDcHook.original && deleteObjectHook.original) {
      LOGFONTW lf{};
      if (getObjectW.original(currentFont(dc), sizeof lf, &lf)) {
        wcsncpy_s(lf.lfFaceName, requested.c_str(), _TRUNCATE);
        HFONT real = createIndirect.original(&lf);
        if (real) {
          HDC mem = createCompatibleDcHook.original(dc);
          if (mem) {
            HGDIOBJ old = SelectObject(mem, real);
            DWORD ret = getFontDataHook.original(mem, table, offset, buffer,
                                                 size);
            SelectObject(mem, old);
            deleteDcHook.original(mem);
            deleteObjectHook.original(real);
            if (ret != GDI_ERROR)
              return ret;
          } else {
            deleteObjectHook.original(real);
          }
        }
      }
    }
  }
  return getFontDataHook.original(dc, table, offset, buffer, size);
}

BOOL WINAPI detourBeginPath(HDC dc) {
  BOOL ret = beginPathHook.original(dc);
  if (ret)
    setPath(dc, true);
  return ret;
}
BOOL WINAPI detourEndPath(HDC dc) {
  BOOL ret = endPathHook.original(dc);
  if (ret)
    setPath(dc, false);
  return ret;
}
BOOL WINAPI detourAbortPath(HDC dc) {
  BOOL ret = abortPathHook.original(dc);
  if (ret)
    setPath(dc, false);
  return ret;
}

HDC WINAPI detourCreateCompatibleDC(HDC dc) {
  HDC mem = createCompatibleDcHook.original(dc);
  if (mem) {
    HDC source = dc;
    HWND wnd = nullptr;
    {
      auto &a = aux();
      AcquireSRWLockShared(&a.lock);
      auto it = a.source.find(dc);
      if (it != a.source.end())
        source = it->second;
      ReleaseSRWLockShared(&a.lock);
    }
    if (!source)
      wnd = activeWindow();
    auto &a = aux();
    AcquireSRWLockExclusive(&a.lock);
    a.refs[mem] += 1;
    if (source) {
      a.source[mem] = source;
      a.refs[source] += 1;
    } else if (wnd) {
      a.window[mem] = wnd;
    }
    ReleaseSRWLockExclusive(&a.lock);
  }
  return mem;
}
BOOL WINAPI detourDeleteDC(HDC dc) {
  BOOL ret = deleteDcHook.original(dc);
  if (ret) {
    auto &a = aux();
    AcquireSRWLockExclusive(&a.lock);
    a.source.erase(dc);
    a.window.erase(dc);
    auto it = a.refs.find(dc);
    if (it != a.refs.end() && --it->second <= 0)
      a.refs.erase(it);
    ReleaseSRWLockExclusive(&a.lock);
  }
  return ret;
}
HDC WINAPI detourGetDC(HWND wnd) {
  HDC dc = getDcHook.original(wnd);
  if (dc) {
    HWND target = wnd ? wnd : activeWindow();
    if (target) {
      auto &a = aux();
      AcquireSRWLockExclusive(&a.lock);
      a.refs[dc] += 1;
      a.window[dc] = target;
      ReleaseSRWLockExclusive(&a.lock);
    }
  }
  return dc;
}
BOOL WINAPI detourReleaseDC(HWND wnd, HDC dc) {
  {
    auto &a = aux();
    AcquireSRWLockExclusive(&a.lock);
    auto it = a.refs.find(dc);
    if (it != a.refs.end() && --it->second <= 0) {
      a.refs.erase(it);
      a.window.erase(dc);
    }
    ReleaseSRWLockExclusive(&a.lock);
  }
  return releaseDcHook.original(wnd, dc);
}

bool isDispatchStub(const void *p) {
  if (!p)
    return false;
  uint32_t ins[3]{};
  std::memcpy(ins, p, sizeof ins);
  const bool adrp = (ins[0] & 0x9F000000) == 0x90000000;
  if (!adrp)
    return false;
  // adrp xN; add xN, xN, #imm; b ... (ARM64X dispatch helper)
  if ((ins[1] & 0xFFC00000) == 0x91000000 &&
      (ins[2] & 0x7C000000) == 0x14000000)
    return true;
  // adrp xN; ldr xN, [xN, #imm]; br xN (unresolved indirect thunk)
  return (ins[1] & 0xFFC00000) == 0xF9400000 &&
         (ins[2] & 0xFFFFFC1F) == 0xD61F0000;
}

template <class Fn>
bool bind(Hook<Fn> &hook, void *address, Fn detour) {
  if (!address)
    return false;
  void *body = followBranch(address);
  if (isDispatchStub(body))
    return false;
  return hook.install(reinterpret_cast<Fn>(body), detour);
}

LONG WINAPI detourNtExtTextOut(HDC dc, int x, int y, UINT options,
                               const RECT *clip, LPCWSTR text, UINT count,
                               const INT *dx, DWORD codePage) {
  if (!rawNtExtTextOut)
    return 0;
  // Nested text output issued while we paint (the opaque background fill, or
  // anything the renderer itself calls) goes straight to the kernel stub.
  if (textHookDepth || !active.load(std::memory_order_acquire))
    return rawNtExtTextOut(dc, x, y, options, clip, text, count, dx, codePage);
  TextScope scope;
  if (paint(dc, x, y, options, clip, text, count, dx))
    return TRUE;
  return rawNtExtTextOut(dc, x, y, options, clip, text, count, dx, codePage);
}

bool installNtTextHook() {
  HMODULE win32u = GetModuleHandleW(L"win32u.dll");
  if (!win32u)
    win32u = LoadLibraryW(L"win32u.dll");
  auto stub = reinterpret_cast<BYTE *>(
      win32u ? GetProcAddress(win32u, "NtGdiExtTextOutW") : nullptr);
  if (!stub)
    return false;
  uint32_t ins[2]{};
  std::memcpy(ins, stub, sizeof ins);
  // win32u syscall stub: svc #imm16; ret. Only this exact shape is hooked.
  if ((ins[0] & 0xFFE0001Fu) != 0xD4000001u || ins[1] != 0xD65F03C0u)
    return false;
  // Private executable copy of the untouched stub for pass-through calls.
  auto copy = static_cast<BYTE *>(VirtualAlloc(nullptr, 0x1000,
                                               MEM_COMMIT | MEM_RESERVE,
                                               PAGE_EXECUTE_READWRITE));
  if (!copy)
    return false;
  std::memcpy(copy, stub, 8);
  FlushInstructionCache(GetCurrentProcess(), copy, 8);
  // Relay within branch range of the stub:
  //   ldr x16, [pc, #8]; br x16; .quad detour
  auto relay = static_cast<BYTE *>(nearbyAlloc(stub, 0x1000));
  if (!relay) {
    VirtualFree(copy, 0, MEM_RELEASE);
    return false;
  }
  std::memcpy(relay, &ldrX16Lit8, 4);
  std::memcpy(relay + 4, &brX16, 4);
  void *detour = reinterpret_cast<void *>(&detourNtExtTextOut);
  std::memcpy(relay + 8, &detour, sizeof detour);
  const int64_t delta = int64_t(reinterpret_cast<uintptr_t>(relay)) -
                        int64_t(reinterpret_cast<uintptr_t>(stub));
  if (delta % 4 || delta < -(1ll << 27) || delta >= (1ll << 27)) {
    VirtualFree(relay, 0, MEM_RELEASE);
    VirtualFree(copy, 0, MEM_RELEASE);
    return false;
  }
  const uint32_t branch = 0x14000000u | (uint32_t(delta / 4) & 0x03FFFFFFu);
  DWORD saved = 0;
  if (!VirtualProtect(stub, 4, PAGE_EXECUTE_READWRITE, &saved)) {
    VirtualFree(relay, 0, MEM_RELEASE);
    VirtualFree(copy, 0, MEM_RELEASE);
    return false;
  }
  std::memcpy(stub, &branch, 4);
  FlushInstructionCache(GetCurrentProcess(), stub, 4);
  DWORD ignored = 0;
  VirtualProtect(stub, 4, saved, &ignored);
  rawNtExtTextOut = reinterpret_cast<NtExtTextOutFn>(copy);
  ntTextHooked.store(true, std::memory_order_release);
  return true;
}
} // namespace

bool installGdi() {
  auto gdi = GetModuleHandleW(L"gdi32.dll");
  if (!gdi)
    gdi = LoadLibraryW(L"gdi32.dll");
  auto full = GetModuleHandleW(L"gdi32full.dll");
  if (!full)
    full = LoadLibraryW(L"gdi32full.dll");
  auto user = GetModuleHandleW(L"user32.dll");
  if (!user)
    user = LoadLibraryW(L"user32.dll");
  auto api = [&](const char *name, bool preferFull = false) -> void * {
    void *inGdi = gdi ? reinterpret_cast<void *>(GetProcAddress(gdi, name))
                      : nullptr;
    void *inFull = full ? reinterpret_cast<void *>(GetProcAddress(full, name))
                        : nullptr;
    auto usable = [](void *p) {
      return p && !isDispatchStub(followBranch(p));
    };
    if (preferFull && usable(inFull))
      return inFull;
    if (usable(inGdi))
      return inGdi;
    if (usable(inFull))
      return inFull;
    if (user) {
      void *inUser =
          reinterpret_cast<void *>(GetProcAddress(user, name));
      if (usable(inUser))
        return inUser;
    }
    return inGdi ? inGdi : inFull;
  };
  unsigned count = 0;
  // Must precede the export detours: once the syscall stub is hooked, every
  // GDI text run (ExtTextOut, TextOut, DrawText) funnels through it.
  installNtTextHook();
  count += bind(extTextOut, api("ExtTextOutW"), detourExtTextOut);
  count += bind(extTextOutA, api("ExtTextOutA"), detourExtTextOutA);
  count += bind(textOut, api("TextOutW"), detourTextOut);
  count += bind(textOutA, api("TextOutA"), detourTextOutA);
  // MacType prefers gdi32full!CreateFontIndirectWImpl for font creation.
  void *createW = nullptr;
  if (full) {
    createW = reinterpret_cast<void *>(
        GetProcAddress(full, "CreateFontIndirectWImpl"));
    if (!createW)
      createW = reinterpret_cast<void *>(
          GetProcAddress(full, "CreateFontIndirectW"));
  }
  if (!createW)
    createW = api("CreateFontIndirectW", true);
  count += bind(createIndirect, createW, detourCreateIndirect);
  count += bind(createIndirectEx, api("CreateFontIndirectExW", true),
                detourCreateIndirectEx);
  count += bind(createFont, api("CreateFontW"), detourCreateFont);
  count += bind(getObjectW, api("GetObjectW"), detourGetObjectW);
  count += bind(getObjectA, api("GetObjectA"), detourGetObjectA);
  count += bind(getTextFaceW, api("GetTextFaceW"), detourGetTextFaceW);
  count += bind(getTextFaceA, api("GetTextFaceA"), detourGetTextFaceA);
  count += bind(getTextFaceAliasW, api("GetTextFaceAliasW"),
                detourGetTextFaceAlias);
  count += bind(deleteObjectHook, api("DeleteObject"), detourDeleteObject);
  count += bind(getGlyphOutlineW, api("GetGlyphOutlineW"),
                detourGetGlyphOutlineW);
  count += bind(getGlyphOutlineA, api("GetGlyphOutlineA"),
                detourGetGlyphOutlineA);
  count += bind(removeFontResourceExW, api("RemoveFontResourceExW"),
                detourRemoveFontResourceEx);
  count += bind(getStockObjectHook, api("GetStockObject"),
                detourGetStockObject);
  count += bind(beginPathHook, api("BeginPath"), detourBeginPath);
  count += bind(endPathHook, api("EndPath"), detourEndPath);
  count += bind(abortPathHook, api("AbortPath"), detourAbortPath);
  count += bind(getFontDataHook, api("GetFontData"), detourGetFontData);
  count += bind(createCompatibleDcHook, api("CreateCompatibleDC"),
                detourCreateCompatibleDC);
  count += bind(deleteDcHook, api("DeleteDC"), detourDeleteDC);
  count += bind(getDcHook, api("GetDC"), detourGetDC);
  count += bind(releaseDcHook, api("ReleaseDC"), detourReleaseDC);
  return ntTextHooked.load(std::memory_order_acquire) ||
         count >= 2; // text output hook is mandatory; others optional
}
} // namespace yy::hook
