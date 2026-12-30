// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "font_options.hpp"
namespace yy::tuning {
inline constexpr auto standard = L"8,77,86,77,8";
inline constexpr auto light = L"0,85,86,85,0";
inline int filter(const Ini &p) {
  auto taps = font::tuple<5>(p.get(L"General", L"LcdFilterWeight"), 0, 255);
  if (!taps || font::tuple<6>(p.get(L"General", L"PixelLayout"), -64, 64))
    return 0;
  return taps == font::tuple<5>(standard, 0, 255) ? 1
         : taps == font::tuple<5>(light, 0, 255)  ? 2
                                                  : 3;
}
inline void filter(Ini &p, int preset) {
  if (!preset) {
    p.eraseField(L"General", L"LcdFilterWeight");
    return;
  }
  p.eraseField(L"General", L"PixelLayout");
  auto custom = p.get(L"General", L"LcdFilterWeight");
  if (!font::tuple<5>(custom, 0, 255) || filter(p) != 3)
    custom = L"16,64,96,64,16";
  p.set(L"General", L"LcdFilterWeight",
        preset == 1   ? standard
        : preset == 2 ? light
                      : custom);
  p.set(L"General", L"LcdFilter", preset == 2 ? L"2" : L"1");
}
inline void setStyle(Ini &p, const S &family, size_t index, int value) {
  const auto &field = font::settings.at(index);
  if (family.empty())
    p.set(L"General", field.name, std::to_wstring(value));
  else {
    auto parts = font::split(p.get(L"Individual", family), 256);
    if (parts.size() < 6)
      parts.resize(6);
    parts[index] = std::to_wstring(value);
    p.set(L"Individual", family, font::join(parts));
  }
}
inline constexpr auto substitutions = L"FontSubstitutes";
using Mapping = std::pair<S, S>;
inline std::vector<Mapping> mappings(const Ini &p) {
  std::vector<Mapping> result;
  Names seen;
  auto rows = p.rows(substitutions);
  // Match Ini::get: the last definition of a family wins.
  for (auto i = rows.rbegin(); i != rows.rend(); ++i) {
    auto line = clean(p.lines[*i]);
    auto sep = line.find(L'=');
    if (sep == S::npos) continue;
    auto from = trim(line.substr(0, sep));
    if (!from.empty() && seen.insert(key(from)).second)
      result.emplace_back(from, trim(line.substr(sep + 1)));
  }
  std::reverse(result.begin(), result.end());
  return result;
}
enum class MappingStatus { valid, incomplete, invalid, duplicate };
inline MappingStatus checkMapping(const Ini &p, const S &original, S from, S to) {
  from = trim(from);
  to = trim(to);
  if (from.empty() || to.empty()) return MappingStatus::incomplete;
  if ((from + to).find_first_of(L"\r\n;=[]") != S::npos)
    return MappingStatus::invalid;
  const S missing(1, L'\0');
  if (key(original) != key(from) && p.get(substitutions, from, missing) != missing)
    return MappingStatus::duplicate;
  return MappingStatus::valid;
}
inline void putMapping(Ini &p, const S &original, S from, S to) {
  from = trim(from);
  to = trim(to);
  if (checkMapping(p, original, from, to) != MappingStatus::valid)
    throw std::invalid_argument("Invalid font mapping");
  if (!original.empty() && from != original) {
    for (auto i : p.rows(substitutions)) {
      auto &line = p.lines[i];
      auto sep = line.find(L'=');
      if (sep != S::npos && key(line.substr(0, sep)) == key(original))
        line.replace(0, sep, from);
    }
  }
  p.set(substitutions, from, to);
}
inline void restoreField(Ini &p, const Ini &base, const S &section, const S &field) {
  if (field.empty()) return;
  const S missing(1, L'\0');
  auto value = base.get(section, field, missing);
  if (p.get(section, field, missing) == value) return;
  if (value == missing)
    p.eraseField(section, field);
  else
    p.set(section, field, value);
}

// Per-font styles and the shadow components are packed in one INI value.
// Restore just the selected component, including any inherited empty slot.
inline void resetOne(Ini &p, const Ini &base, const S &id, const S &section,
                     const S &family = {}) {
  if (id == L"Specific") {
    if (p.get(L"Individual", family).empty() != base.get(L"Individual", family).empty())
      restoreField(p, base, L"Individual", family);
    return;
  }
  if (id == L"LcdFilter") {
    for (auto field : {L"LcdFilter", L"LcdFilterWeight", L"PixelLayout"})
      restoreField(p, base, L"General", field);
    return;
  }
  if (id == L"Shadow") {
    // Restoring the enable flag must not discard edits to an enabled shadow.
    if (font::ShadowPair::parse(p.get(L"General", L"Shadow")).has_value() !=
        font::ShadowPair::parse(base.get(L"General", L"Shadow")).has_value())
      restoreField(p, base, L"General", L"Shadow");
    return;
  }
  if (id == L"OffsetX" || id == L"OffsetY" || id == L"Opacity" ||
      id == L"Shade" || id == L"DualShadow" || id == L"SecondOpacity" ||
      id == L"SecondShade") {
    using Pair = font::ShadowPair;
    auto original = base.get(L"General", L"Shadow");
    auto before = Pair::parse(original).value_or(Pair{});
    auto value = Pair::parse(p.get(L"General", L"Shadow"));
    if (!value) return;
    auto old = value->serialize();
    if (id == L"OffsetX") value->x = before.x;
    if (id == L"OffsetY") value->y = before.y;
    if (id == L"Opacity") value->opacity = before.opacity;
    if (id == L"Shade") value->color = before.color;
    if (id == L"DualShadow") value->dual = before.dual;
    if (id == L"SecondOpacity") value->secondOpacity = before.secondOpacity;
    if (id == L"SecondShade") value->secondColor = before.secondColor;
    auto next = value->serialize();
    if (next != old)
      p.set(L"General", L"Shadow", !original.empty() && next == before.serialize() ? original : next);
    return;
  }
  const S field = id == L"GridFit" || id == L"Hinting" ? L"HintingMode" :
                  id == L"PixelOrder" || id == L"AA" ? L"AntiAliasMode" :
                  id == L"Kerning" ? L"EnableKerning" :
                  id == L"NativeEnabled" ? L"DirectWrite" :
                  id == L"Sub" ? L"FontSubstitutes" :
                  id == L"Weights" ? L"LcdFilterWeight" :
                  id == L"Gamma" ? L"GammaValue" :
                  id == L"Weight" ? L"RenderWeight" :
                  id == L"Level" ? L"ClearTypeLevel" : id;
  if (!family.empty()) {
    for (size_t i = 0; i < font::settings.size(); ++i) {
      if (field != font::settings[i].name) continue;
      auto parts = font::split(p.get(L"Individual", family), 256);
      auto defaults = font::split(base.get(L"Individual", family), 256);
      auto target = i < defaults.size() ? defaults[i] : S{};
      if ((i < parts.size() ? parts[i] : S{}) == target) return;
      if (i >= parts.size()) parts.resize(i + 1);
      parts[i] = target;
      p.set(L"Individual", family, font::join(parts));
      return;
    }
  }
  S group = (id == L"Gamma" || id == L"Contrast") ? section :
            (id == L"Level" || id == L"RenderingMode") ? L"DirectWrite" : L"General";
  restoreField(p, base, group, field);
}
inline void reset(Ini &p, const Ini &base) {
  for (auto name :
       {L"GammaValue",      L"Contrast",      L"AntiAliasMode", L"GammaMode",
        L"FontSubstitutes", L"HintingMode",   L"RenderWeight",  L"LcdFilter",
        L"TextTuning",      L"TextTuningR",   L"TextTuningG",   L"TextTuningB",
        L"BolderMode",      L"NormalWeight",  L"BoldWeight",    L"ItalicSlant",
        L"EnableKerning",   L"HintSmallFont", L"Shadow",        L"MaxHeight",
        L"LcdFilterWeight", L"PixelLayout",   L"DirectWrite"})
    restoreField(p, base, L"General", name);
  for (auto name :
       {L"GammaValue", L"Contrast", L"ClearTypeLevel", L"RenderingMode"})
    restoreField(p, base, L"DirectWrite", name);
  for (auto section : {L"Individual", L"FontSubstitutes"}) {
    Names fields;
    for (const auto *source : {static_cast<const Ini *>(&p), &base})
      for (auto i : source->rows(section)) {
        auto line = clean(source->lines[i]);
        if (auto pos = line.find(L'='); pos != S::npos)
          fields.insert(trim(line.substr(0, pos)));
      }
    for (auto &name : fields)
      restoreField(p, base, section, name);
  }
}
} // namespace yy::tuning
