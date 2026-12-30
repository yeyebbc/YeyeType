// SPDX-License-Identifier: GPL-3.0-only
#include "../ui/locale.hpp"
#include "../ui/accent.hpp"
#include "../ui/preview.hpp"
#include "../ui/processes.hpp"
#include <iostream>
#define CHECK(expr)                                                            \
  if (!(expr))                                                                 \
  throw std::runtime_error(#expr)
using namespace yy;
int wmain(int argc, wchar_t **argv) try {
  CHECK(argc == 2);
  std::ifstream input(fs::path(argv[1]), std::ios::binary);
  CHECK(input.good());
  std::string raw((std::istreambuf_iterator<char>(input)), {});
  int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.c_str(),
                              int(raw.size()), nullptr, 0);
  CHECK(n > 0);
  S xml(n, 0);
  CHECK(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.c_str(),
                            int(raw.size()), xml.data(), n) == n);
  CHECK(accent::parse(L"#73d6ff") == accent::sky);
  CHECK(accent::parse(L"1F4191") == accent::navy);
  CHECK(!accent::parse(L"12345") && !accent::parse(L"#zz0088"));
  Ini settings;
  CHECK(accent::Choice::read(settings).mode == 0);
  CHECK(accent::Choice{}.markup(xml).find(accent::hex(accent::sky)) != S::npos);
  for (auto rgb : accent::fluentPalette) {
    accent::Choice{1, rgb}.write(settings);
    auto saved = accent::Choice::read(settings);
    CHECK(saved.mode == 1 && saved.custom == rgb);
    CHECK(saved.markup(xml).find(accent::hex(rgb)) != S::npos);
    CHECK(accent::luminance(accent::textColor(rgb, false)) <= .125);
    CHECK(accent::luminance(accent::textColor(rgb, true)) >= .34);
    saved.mode = 2;
    saved.write(settings);
    CHECK(saved.brushes(false).empty() && saved.brushes(true).empty());
    CHECK(accent::Choice::read(settings).custom == rgb);
  }
  auto light = accent::Choice{}.brushes(false);
  auto pill = [](unsigned rgb) {
    return L"x:Key=\"ComboBoxItemPillFillBrush\" Color=\"" + accent::hex(rgb) + L"\"";
  };
  CHECK(light.find(pill(accent::lightBlue)) != S::npos);
  CHECK(accent::Choice{}.brushes(true).find(pill(accent::sky)) != S::npos);
  const accent::Choice customPill{1, 0xCF3476}, windowsPill{2};
  CHECK(customPill.brushes(false).find(pill(customPill.custom)) != S::npos);
  CHECK(windowsPill.brushes(false).empty());
  CHECK(light.find(accent::hex(accent::lightBlue)) != S::npos);
  CHECK(light.find(accent::hex(accent::navy)) != S::npos);
  CHECK(accent::Choice{}.brushes(true).find(accent::hex(accent::sky)) != S::npos);
  for (int weight : {0, 6, 12}) {
    auto fill = accent::mix(accent::lightBlue, accent::navy, weight);
    auto lum = accent::luminance(fill) + .05;
    CHECK(accent::onColor(fill) == 0xffffff);
    CHECK(1.05 / lum >= 4.5);
    CHECK((accent::luminance(0xeaebec) + .05) / lum >= 3.);
  }
  Names strings;
  for (auto &item : yy::locale::strings) {
    CHECK(strings.insert(S(item.source)).second);
    CHECK(*item.traditional && *item.english);
    for (S value : {S(item.english), S(item.traditional)}) {
      CHECK(std::count(item.source.begin(), item.source.end(), L'%') ==
            std::count(value.begin(), value.end(), L'%'));
    }
  }
  using Lang = yy::locale::Language;
  CHECK(yy::locale::preferred({}) == Lang::Simplified);
  for (auto code : {Lang::English, Lang::Traditional, Lang::Simplified}) {
    yy::locale::active = code;
    Ini global;
    global.set(L"YeyeType", L"Language", yy::locale::tag(code));
    CHECK(yy::locale::preferred(global) == code);
    auto result = yy::locale::markup(xml);
    CHECK(result.find(L"x:Name=\"Language\"") != S::npos);
    CHECK(result.find(L"x:Name=\"Profile\"") != S::npos);
    CHECK(result.find(L"Content=\"简体中文\"") != S::npos);
    CHECK(result.find(L"Content=\"繁體中文\"") != S::npos);
    CHECK(result.find(L"Content=\"English\"") != S::npos);
    CHECK(result.find(tr(L"进程管理器")) != S::npos);
    CHECK(result.find(tr(L"界面语言")) != S::npos);
    const auto placeholder = code == Lang::English
        ? L"The quick brown fox jumps over the lazy dog."
        : code == Lang::Traditional ? L"我能生吞玻璃而不傷身體" : L"我能生吞玻璃而不伤身体";
    CHECK(result.find(S(L"PlaceholderText=\"") + placeholder + L"\"") != S::npos);
    for (auto rule : {L"排除进程", L"只禁用渲染", L"只禁用字体替换", L"加入白名单"})
      CHECK(result.find(S(L"Content=\"") + tr(rule) + L"\"") != S::npos);
    CHECK(yy::preview::samples(L"字体渲染", L"通用设置")[0].text ==
          L"通用设置");
    CHECK(yy::processes::source(1) == tr(L"全局"));
    if (code == Lang::English) {
      for (auto pos = result.find(L"<Button "); pos != S::npos;
           pos = result.find(L"<Button ", pos + 1)) {
        auto button = result.substr(pos, result.find(L'>', pos) - pos);
        auto start = button.find(L"Content=\"");
        if (start == S::npos) {
          // A compound button exposes its label beside a trailing icon.
          CHECK(button.find(L"AutomationProperties.Name=\"") != S::npos);
          CHECK(button.back() != L'/');
          auto end = result.find(L"</Button>", pos);
          CHECK(end != S::npos);
          button = result.substr(pos, end - pos);
          if (button.find(L"x:Name=\"AccentChip\"") != S::npos) {
            CHECK(button.find(tr(L"选择颜色")) != S::npos);
            continue;
          }
          start = button.find(L"<TextBlock Text=\"");
          CHECK(start != S::npos);
          start += S(L"<TextBlock Text=\"").size();
        } else {
          start += S(L"Content=\"").size();
        }
        auto label = button.substr(start, button.find(L'"', start) - start);
        CHECK(!label.empty() &&
              std::count(label.begin(), label.end(), L' ') <= 2);
      }
      const auto count =
          std::count_if(result.begin(), result.end(),
                        [](wchar_t c) { return c >= 0x4e00 && c <= 0x9fff; });
      CHECK(count ==
            8); // The two language names are deliberately not translated.
      CHECK(result.find(L"Regular weight") != S::npos);
      CHECK(result.find(L"GridInstall") == S::npos);
      CHECK(result.find(L"ApplyBoth") == S::npos);
    }
    if (code == Lang::Simplified)
      CHECK(xml == result);
  }
  std::cout << strings.size()
            << " localized strings, three UI languages passed\n";
  return 0;
} catch (std::exception const &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
