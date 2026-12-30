// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "arm64_hook.hpp"
#include "hook_state.hpp"
#include "loader.hpp"
#include "raster.hpp"
#include <atomic>
#include <memory>

namespace yy::hook {
// Owned by hook.cpp. Detours take the lock for the whole draw; the watchdog
// takes it exclusively when refreshing the profile.
extern std::atomic<bool> active;
extern std::atomic<unsigned> fontEpoch; // bumped when a font resource is removed
extern inject::HookState *state;
extern SRWLOCK lock;
extern Client client;
struct Guard {
  Guard() { AcquireSRWLockExclusive(&lock); }
  ~Guard() { ReleaseSRWLockExclusive(&lock); }
};
bool installGdi();
bool installDWrite();
bool installD2D();

// One FreeType library, tuning/alpha tables and font-face cache per drawing
// thread. Constructing a Raster for every text call re-parses the font file
// and recomputes the gamma tables, which stalls GDI-heavy UI threads.
// The key is the profile content, so saved edits invalidate the cache.
inline detail::Raster *cachedRaster(const Ini &profile, unsigned ink = 0) {
  struct Cache {
    size_t key{};
    unsigned color{};
    unsigned epoch{};
    std::unique_ptr<detail::Raster> value;
  };
  static thread_local Cache cache;
  size_t key = 1469598103934665603ULL;
  for (const auto &line : profile.lines)
    for (wchar_t ch : line) {
      key ^= size_t(ch);
      key *= 1099511628211ULL;
    }
  const unsigned epoch = fontEpoch.load(std::memory_order_acquire);
  if (!cache.value || cache.key != key || cache.color != ink ||
      cache.epoch != epoch) {
    cache.value = std::make_unique<detail::Raster>(profile, ink);
    cache.key = key;
    cache.color = ink;
    cache.epoch = epoch;
  }
  return cache.value.get();
}

// DirectWrite / Direct2D settings derived from the live profile, following
// MacType 05052e8 directwrite.cpp. Windows keeps rasterizing these APIs; the
// injected detours only adjust parameters, antialias mode and alignment.
struct GraphicsParams {
  bool enabled = false;
  int renderingMode = 5; // raw [DirectWrite] RenderingMode (0..6)
  DWRITE_RENDERING_MODE dwMode = DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC;
  DWRITE_GRID_FIT_MODE gridFit = DWRITE_GRID_FIT_MODE_DEFAULT;
  D2D1_TEXT_ANTIALIAS_MODE antialias = D2D1_TEXT_ANTIALIAS_MODE_DEFAULT;
};
GraphicsParams graphicsParams();
// Add-ref'ed reference to the cached rendering params; null when disabled or
// when DWrite refused to create them (callers fall back to the original).
detail::Com<IDWriteRenderingParams> dwRenderingParams();
detail::Com<IDWriteRenderingParams> d2dRenderingParams();
// Font substitution shared with the GDI font-creation detours. Returns an
// empty string when the profile leaves this face alone.
S substituteFaceName(const Ini &profile, const S &face);
} // namespace yy::hook
