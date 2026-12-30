// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "locale.hpp"
#include "renderer.hpp"
#include <array>

namespace yy::preview {
inline constexpr std::array<int, 10> sizes{12, 14, 16, 18, 20,
                                           22, 24, 28, 32, 40};
inline constexpr int normalSize = 4;
inline bool freeType(Backend backend) { return backend == Backend::Gdi; }
struct Sample {
  S family;
  S text;
  bool operator==(const Sample &) const = default;
};
inline std::vector<Sample> samples(const S &font, const S &text) {
  if (!trim(text).empty())
    return {{font.empty() ? L"Segoe UI" : font, text}};
  return {
      {font.empty() ? L"Segoe UI" : font, L"YeyeType   Aa   0123456789"},
      {font.empty() ? L"Microsoft YaHei UI" : font, L"永和九年，岁在癸丑。"}};
}
inline int width(const Sample &sample, int px) {
  // Draw on a wider temporary canvas. Trim only unpainted trailing pixels,
  // never rescale a glyph bitmap to fit the XAML column.
  return std::clamp(int(sample.text.size()) * px * 2 + 32, 256, 8192);
}
struct Extent {
  int width = 1, height;
  explicit Extent(int px) : height(int(std::ceil(1.25 * px)) + 10) {}
  // Both samples share the union of their bounds. Only right and bottom
  // whitespace is trimmed, so a weight change cannot move the baseline.
  void include(const Image &img, unsigned paper = 0xffffff) {
    height = std::min(height, img.height);
    for (int y = 0; y < img.height; ++y) {
      auto row = img.pixels.data() + size_t(y) * img.width;
      for (int x = img.width - 1; x >= 0; --x) {
        if (row[x] != (paper | 0xff000000u)) {
          width = std::max(width, std::min(img.width, x + 8));
          height = std::max(height, std::min(img.height, y + 4));
          break;
        }
      }
    }
  }
};
} // namespace yy::preview
