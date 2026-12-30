// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "renderer.hpp"
#include <dwrite_3.h>

// One mapping for both the in-app previews and injected processes. Parameter
// selection adapted from MacType 05052e8 settings.cpp / directwrite.cpp.
namespace yy::dw {
struct Params {
  float gamma, contrast, level;
  DWRITE_PIXEL_GEOMETRY geometry;
  DWRITE_RENDERING_MODE mode;
  DWRITE_GRID_FIT_MODE grid;
};
// system is the monitor's pixel geometry. MacType's Normal/Light AA modes are
// grayscale settings for the GDI renderer, not a request to disable ClearType
// on DirectWrite; only the explicit LCD modes (2..5) override the monitor.
inline Params read(const Ini &ini,
                   DWRITE_PIXEL_GEOMETRY system = DWRITE_PIXEL_GEOMETRY_FLAT) {
  const float gamma = float(directWriteGamma(ini));
  const float contrast =
      float(std::clamp(ini.number(L"DirectWrite", L"Contrast", 1), 0., 10.));
  const float level = float(std::clamp(
      ini.number(L"DirectWrite", L"ClearTypeLevel", 1), 0., 1.));
  const int aa =
      int(std::clamp(ini.number(L"General", L"AntiAliasMode", 0), -1., 6.));
  const auto geometry = aa == 2 || aa == 4   ? DWRITE_PIXEL_GEOMETRY_RGB
                        : aa == 3 || aa == 5 ? DWRITE_PIXEL_GEOMETRY_BGR
                                              : system;
  const int mode = int(std::clamp(
      ini.number(L"DirectWrite", L"RenderingMode", 5), 0., 6.));
  const int hint =
      int(std::clamp(ini.number(L"General", L"HintingMode", 0), 0., 3.));
  auto grid = hint == 0   ? DWRITE_GRID_FIT_MODE_DEFAULT
              : hint == 1 ? DWRITE_GRID_FIT_MODE_DISABLED
                          : DWRITE_GRID_FIT_MODE_ENABLED;
  return {gamma, contrast, level, geometry,
          DWRITE_RENDERING_MODE(mode), grid};
}
} // namespace yy::dw
