// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#include <cerrno>
#include <optional>

// MacType 05052e8 settings.cpp: a blank Individual field inherits General.
// Keep the profile strings untouched, including unrecognized trailing fields.
namespace yy::font {
inline std::vector<S> split(const S &value, size_t limit = 8) {
  std::vector<S> fields;
  size_t begin = 0;
  while (fields.size() < limit) {
    auto end = value.find(L',', begin);
    fields.push_back(trim(value.substr(begin, end - begin)));
    if (end == S::npos)
      break;
    begin = end + 1;
  }
  return fields;
}
inline S join(const std::vector<S> &fields) {
  S value;
  for (size_t i = 0; i < fields.size(); ++i) {
    if (i)
      value += L",";
    value += fields[i];
  }
  return value;
}
inline std::optional<int> integer(const S &field, int low, int high) {
  if (field.empty())
    return {};
  wchar_t *end = nullptr;
  errno = 0;
  long number = std::wcstol(field.c_str(), &end, 10);
  if (errno == ERANGE || *end || number < low || number > high)
    return {};
  return int(number);
}
template <size_t N>
inline std::optional<std::array<int, N>> tuple(const S &text, int low,
                                               int high) {
  auto fields = split(text, N + 1);
  if (fields.size() != N)
    return {};
  std::array<int, N> out{};
  for (size_t i = 0; i < N; ++i) {
    auto v = integer(fields[i], low, high);
    if (!v)
      return {};
    out[i] = *v;
  }
  return out;
}
struct Field {
  const wchar_t *name;
  int low, high;
};
inline constexpr std::array<Field, 6> settings{{{L"HintingMode", 0, 3},
                                                {L"AntiAliasMode", -1, 6},
                                                {L"NormalWeight", -32, 32},
                                                {L"BoldWeight", -16, 16},
                                                {L"ItalicSlant", -16, 16},
                                                {L"EnableKerning", 0, 1}}};
struct Options {
  int hint, aa, normal, bold, italic, kerning;
  static Options read(const Ini &ini, const S &individual = {}) {
    auto values = split(individual);
    std::array<int, 6> v{};
    for (size_t i = 0; i < v.size(); ++i) {
      auto f = settings[i];
      int fallback = int(std::clamp(ini.number(L"General", f.name, 0),
                                    double(f.low), double(f.high)));
      v[i] = i < values.size()
                 ? integer(values[i], f.low, f.high).value_or(fallback)
                 : fallback;
    }
    return {v[0], v[1], v[2], v[3], v[4], v[5]};
  }
};
inline S familyName(S name) {
  if (name.starts_with(L"@"))
    name.erase(0, 1);
  return key(name);
}
inline S substitute(const Ini &ini, const S &family) {
  const auto forced = trim(ini.get(L"General", L"ForceChangeFont"));
  if (!forced.empty())
    return forced;
  if (ini.number(L"General", L"FontSubstitutes", 0)) {
    auto mapped = ini.get(L"FontSubstitutes", family);
    if (!mapped.empty())
      return mapped;
  }
  return family;
}
// MacType stores shadow colors as hexadecimal Windows COLORREFs.
// The renderer, ColorPicker and TextLine use 0xRRGGBB instead.
inline unsigned swapRB(unsigned color) {
  return (color & 255) << 16 | (color & 0xff00) | ((color >> 16) & 255);
}
struct Shadow {
  int x{}, y{}, opacity{};
  unsigned color{};
  int divisor = 1;
};
struct ShadowPair {
  int x = 1, y = 1, opacity = 25;
  unsigned color = 0;
  int secondOpacity = 25;
  unsigned secondColor = 0xffffff;
  bool dual = false;
  static std::optional<ShadowPair> parse(const S &value) {
    auto fields = split(value);
    if (fields.size() < 3)
      return {};
    auto dx = integer(fields[0], -256, 256), dy = integer(fields[1], -256, 256),
         alpha = integer(fields[2], 1, 100);
    if (!dx || !dy || !alpha)
      return {};
    ShadowPair pair{*dx, *dy, *alpha};
    auto rgb = [](const S &text) {
      wchar_t *end{};
      auto v = std::wcstoul(text.c_str(), &end, 16);
      return *end || v > 0xffffff ? 0u : swapRB(v);
    };
    if (fields.size() >= 4)
      pair.color = rgb(fields[3]);
    if (fields.size() >= 6) {
      pair.dual = true;
      pair.secondOpacity = integer(fields[4], 1, 100).value_or(pair.opacity);
      pair.secondColor = rgb(fields[5]);
    }
    return pair;
  }
  S serialize() const {
    auto hex = [](unsigned rgb) {
      wchar_t buf[12];
      swprintf_s(buf, L"%06X", swapRB(rgb));
      return S(buf);
    };
    std::vector<S> parts = {std::to_wstring(x), std::to_wstring(y),
                            std::to_wstring(opacity)};
    if (color || dual)
      parts.push_back(hex(color));
    if (dual) {
      parts.push_back(std::to_wstring(secondOpacity));
      parts.push_back(hex(secondColor));
    }
    return join(parts);
  }
  // MacType 05052e8 ft.cpp IsColorDark / FreeTypeDrawBitmap. Choose
  // the more contrasting shadow. Avoid a color jump near the crossover.
  Shadow resolve(unsigned ink) const {
    Shadow result{x, y, opacity, color};
    if (!dual || secondColor == color)
      return result;
    auto lightness = [](unsigned c) {
      auto channel = [](unsigned value) {
        return std::pow((value & 255) / 255., 2.2);
      };
      auto v = 23.9746 * channel(c >> 16) + 73.0653 * channel(c >> 8) +
               6.13799 * channel(c);
      return std::max(0, int(116 * std::cbrt(v / 100.) - 16 + .499));
    };
    auto text = lightness(ink);
    int first = std::abs(lightness(color) - text),
        second = std::abs(lightness(secondColor) - text);
    int difference = std::abs(first - second);
    if (difference < 10)
      return {};
    if (second > first) {
      result.opacity = secondOpacity;
      result.color = secondColor;
    }
    result.divisor = std::max(1, 100 / difference);
    return result;
  }
};
inline Shadow shadowFor(const Ini &ini, unsigned foreground) {
  auto pair = ShadowPair::parse(ini.get(L"General", L"Shadow"));
  return pair ? pair->resolve(foreground) : Shadow{};
}
} // namespace yy::font
