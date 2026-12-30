// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"
#include <string_view>

namespace yy {
namespace locale {
enum class Language { Simplified, Traditional, English };
inline Language active = Language::Simplified;
inline Language preferred(const Ini &global) {
  auto code = global.get(L"YeyeType", L"Language");
  return code == L"zh-TW"   ? Language::Traditional
         : code == L"en-US" ? Language::English
                            : Language::Simplified;
}
inline const wchar_t *tag(Language value) {
  return value == Language::Traditional ? L"zh-TW"
         : value == Language::English   ? L"en-US"
                                        : L"zh-CN";
}
struct Entry {
  std::wstring_view source;
  const wchar_t *traditional, *english;
};
inline constexpr Entry strings[] = {
#include "strings.inc"
};
inline const wchar_t *find(std::wstring_view key) {
  if (active == Language::Simplified)
    return nullptr;
  for (auto &entry : strings)
    if (entry.source == key)
      return active == Language::English ? entry.english : entry.traditional;
  return nullptr;
}
// Main.xaml is a static, trusted template. Translate only complete quoted
// attribute values, before attaching data. Never translate user-provided
// profile names, process names, font families or sample text.
inline S markup(const S &source) {
  if (active == Language::Simplified)
    return source;
  S result;
  size_t pos = 0;
  for (;;) {
    auto start = source.find(L'\"', pos);
    if (start == S::npos) {
      result.append(source, pos, S::npos);
      return result;
    }
    auto end = source.find(L'\"', start + 1);
    if (end == S::npos)
      throw std::invalid_argument("Incomplete XAML string");
    result.append(source, pos, start - pos + 1);
    auto value = std::wstring_view(source).substr(start + 1, end - start - 1);
    if (auto localized = find(value)) {
      for (wchar_t ch : std::wstring_view(localized)) {
        if (ch == L'&')
          result += L"&amp;";
        else if (ch == L'<')
          result += L"&lt;";
        else if (ch == L'\"')
          result += L"&quot;";
        else
          result += ch;
      }
    } else
      result += value;
    result += L'\"';
    pos = end + 1;
  }
}
} // namespace locale
inline const wchar_t *tr(const wchar_t *source) {
  if (auto value = locale::find(source))
    return value;
  return source;
}
} // namespace yy
