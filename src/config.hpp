#pragma once
#if defined(YY_MACTYPE_X64) && defined(_M_X64) && !defined(_M_ARM64EC)
// Standalone settings and local preview on x64.
#elif !defined(__aarch64__) && !defined(_M_ARM64) || defined(_M_ARM64EC)
#error Native ARM64 required
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#include <windows.h>
namespace yy {
namespace fs = std::filesystem;
using S = std::wstring;
using Names = std::set<S>;
enum class Rule { Unload, NoRender, NoSub, Include };
inline constexpr std::array<const wchar_t *, 4> ruleSections{
    L"UnloadDll", L"ExcludeModule", L"ExcludeSub", L"IncludeModule"};
inline const wchar_t *sectionOf(Rule rule) {
  return ruleSections.at(static_cast<size_t>(rule));
}
inline S trim(S s) {
  auto a = s.find_first_not_of(L" \r\t\n");
  return a == S::npos ? L""
                      : s.substr(a, s.find_last_not_of(L" \r\t\n") - a + 1);
}
inline S key(S s) {
  s = trim(s);
  if (!s.empty())
    CharLowerBuffW(s.data(), (DWORD)s.size());
  return s;
}
inline S clean(S s) { return trim(s.substr(0, s.find(L';'))); }
inline S header(S s) {
  s = clean(s);
  return s.size() > 2 && s.front() == L'[' && s.back() == L']'
             ? key(s.substr(1, s.size() - 2))
             : L"";
}
struct Ini {
  std::vector<S> lines;
  static Ini read(fs::path path) {
    // A view may be reading the previous revision when the manager commits
    // an atomic replacement. Keep a snapshot handle which allows renames.
    struct Snapshot {
      HANDLE file;
      ~Snapshot() {
        if (file != INVALID_HANDLE_VALUE)
          CloseHandle(file);
      }
    } input{CreateFileW(path.c_str(), GENERIC_READ,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN,
                        nullptr)};
    if (input.file == INVALID_HANDLE_VALUE)
      throw std::system_error(GetLastError(), std::system_category(),
                              "Cannot read profile");
    std::string raw;
    char block[8192];
    for (;;) {
      DWORD got{};
      if (!ReadFile(input.file, block, sizeof block, &got, nullptr))
        throw std::system_error(GetLastError(), std::system_category(),
                                "Cannot read profile");
      if (!got)
        break;
      if (raw.size() + got > INT_MAX)
        throw std::runtime_error("Profile too large");
      raw.append(block, got);
    }
    S text;
    if (raw.starts_with("\xff\xfe")) {
      if (raw.size() % 2)
        throw std::runtime_error("Broken UTF16");
      text.resize(raw.size() / 2 - 1);
      memcpy(text.data(), raw.data() + 2, raw.size() - 2);
    } else {
      if (raw.starts_with("\xef\xbb\xbf"))
        raw.erase(0, 3);
      UINT encoding = CP_UTF8;
      int n = MultiByteToWideChar(encoding, MB_ERR_INVALID_CHARS, raw.data(),
                                  (int)raw.size(), nullptr, 0);
#ifdef YY_MACTYPE_X64
      // The official CRT.ini, LCD.ini and new.ini ship as Simplified Chinese ANSI.
      if (!n) {
        encoding = 936;
        n = MultiByteToWideChar(encoding, MB_ERR_INVALID_CHARS, raw.data(),
                                (int)raw.size(), nullptr, 0);
      }
#endif
      if (!n)
        throw std::runtime_error("Invalid UTF8");
      text.resize(n);
      MultiByteToWideChar(encoding, 0, raw.data(), (int)raw.size(), text.data(),
                          n);
    }
    Ini out;
    std::wistringstream in(text);
    S line;
    bool section = false;
    while (std::getline(in, line)) {
      if (line.ends_with(L'\r'))
        line.pop_back();
      out.lines.push_back(line);
      section |= !header(line).empty();
    }
    if (!section || text.find(L'\0') != S::npos)
      throw std::runtime_error("Invalid INI");
    return out;
  }
  enum class Backup { Previous, Preserve };
  void save(fs::path p, Backup backup = Backup::Previous) const {
    auto tmp = p;
    tmp += L".new-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(GetCurrentThreadId());
    struct Cleanup {
      const fs::path &path;
      bool armed = false;
      ~Cleanup() {
        if (armed)
          DeleteFileW(path.c_str());
      }
    };
    auto bak = p;
    bak += L".bak";
    Cleanup cleanup{tmp};
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.exceptions(std::ios::badbit | std::ios::failbit);
    cleanup.armed = true;
    f.write("\xff\xfe", 2);
    for (auto line : lines) {
      line += L"\r\n";
      f.write((const char *)line.data(), line.size() * 2);
    }
    f.close();
    if (backup == Backup::Previous && fs::exists(p))
      fs::copy_file(p, bak, fs::copy_options::overwrite_existing);
    for (unsigned retry = 0;; ++retry) {
      if (MoveFileExW(tmp.c_str(), p.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        cleanup.armed = false;
        return;
      }
      const DWORD error = GetLastError();
      if (retry == 5 ||
          (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION &&
           error != ERROR_ACCESS_DENIED))
        throw std::system_error(error, std::system_category(), "Cannot save");
      Sleep(4u << retry);
    }
  }
  std::vector<size_t> rows(S section) const {
    std::vector<size_t> out;
    S cur;
    for (size_t i = 0; i < lines.size(); i++) {
      auto h = header(lines[i]);
      if (!h.empty())
        cur = h;
      else if (cur == key(section) && !clean(lines[i]).empty())
        out.push_back(i);
    }
    return out;
  }
  S get(S section, S field, S fallback = L"") const {
    for (auto i : rows(section)) {
      auto s = clean(lines[i]);
      auto pos = s.find(L'=');
      if (pos != S::npos && key(s.substr(0, pos)) == key(field))
        fallback = trim(s.substr(pos + 1));
    }
    return fallback;
  }
  double number(S section, S field, double d) const {
    try {
      auto v = std::stod(get(section, field));
      return std::isfinite(v) ? v : d;
    } catch (...) {
      return d;
    }
  }
  void add(S sec, S entry) {
    auto it = std::find_if(lines.begin(), lines.end(),
                           [&](auto s) { return header(s) == key(sec); });
    if (it == lines.end()) {
      lines.push_back(L"[" + sec + L"]");
      lines.push_back(entry);
    } else
      lines.insert(it + 1, entry);
  }
  void set(S sec, S field, S value) {
    if ((field + value).find_first_of(L"\r\n;") != S::npos)
      throw std::invalid_argument("Invalid value");
    bool found = false;
    for (auto i : rows(sec)) {
      auto &l = lines[i];
      auto pos = l.find(L'=');
      if (pos != S::npos && key(l.substr(0, pos)) == key(field)) {
        auto comment = l.find(L';');
        l = l.substr(0, pos + 1) + value +
            (comment == S::npos ? L"" : L" " + l.substr(comment));
        found = true;
      }
    }
    if (!found)
      add(sec, field + L"=" + value);
  }
  void eraseField(const S &section, const S &field) {
    auto indices = rows(section);
    for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
      auto &line = lines[*it];
      auto sep = line.find(L'=');
      if (sep == S::npos || key(line.substr(0, sep)) != key(field))
        continue;
      auto comment = line.find(L';');
      if (comment == S::npos)
        lines.erase(lines.begin() + *it);
      else
        line.erase(0, comment);
    }
  }
  Names names(S sec) const {
    Names n;
    for (auto i : rows(sec))
      n.insert(key(clean(lines[i])));
    return n;
  }
  // Resolve a copy for the current host. Never flatten overrides into the
  // stored INI. MacType replaces named lists, but inherits scalar settings.
  Ini forApplication(const S &exe) const {
    Ini result = *this;
    const auto file = fs::path(exe).filename().wstring();
    auto nameOverride = trim(get(L"General@" + file, L"Alternative"));
    const auto suffix = L"@" + (nameOverride.empty() ? file : nameOverride);
    for (const S section :
         {L"General", L"FreeType", L"DirectWrite", L"YeyeType"}) {
      for (const S &name : {section, section + suffix}) {
        if (name == section && section != L"FreeType")
          continue;
        for (auto i : rows(name)) {
          auto entry = clean(lines[i]);
          auto sep = entry.find(L'=');
          if (!sep || sep == S::npos)
            continue;
          result.set(section == L"FreeType" ? L"General" : section,
                     trim(entry.substr(0, sep)), trim(entry.substr(sep + 1)));
        }
      }
    }
    for (const S section : {L"Individual", L"FontSubstitutes"}) {
      auto target = key(section + suffix);
      if (std::none_of(lines.begin(), lines.end(),
                       [&](auto &l) { return header(l) == target; }))
        continue;
      for (auto i : result.rows(section))
        result.lines[i].clear();
      for (auto i : rows(section + suffix))
        result.add(section, lines[i]);
    }
    return result;
  }
  bool setRule(Rule rule, S name, bool on) {
    name = key(name);
    if (name.size() <= 4 || name.size() > 255 || !name.ends_with(L".exe") ||
        name.find_first_of(L"[];=\\/\r\n\t:*?\"<>|") != S::npos)
      throw std::invalid_argument("Invalid filename");
    auto section = sectionOf(rule);
    auto idx = rows(section);
    bool found = false;
    for (auto it = idx.rbegin(); it != idx.rend(); ++it)
      if (key(clean(lines[*it])) == name) {
        if (on)
          return false;
        auto comment = lines[*it].find(L';');
        if (comment != S::npos)
          lines[*it] = lines[*it].substr(comment);
        else
          lines.erase(lines.begin() + *it);
        found = true;
      }
    if (on)
      add(section, name);
    return found || on;
  }
  void exclude(S name, bool on) { setRule(Rule::Unload, std::move(name), on); }
};
enum class Action { Protected, Skip, NoRender, NoSub, Eligible };
struct Verdict {
  Action action;
  unsigned source;
};
struct Policy {
  struct Set {
    Names g, p;
    unsigned hit(const S &name) const {
      return (unsigned)g.count(name) + 2 * (unsigned)p.count(name);
    }
  };
  Set unload, excluded, noSub, include;
  bool allowOnly;
  Policy(const Ini &g, const Ini &p, bool white = false) : allowOnly(white) {
    auto pair = [&](S section) {
      return Set{g.names(section), p.names(section)};
    };
    unload = pair(L"UnloadDll");
    excluded = pair(L"ExcludeModule");
    noSub = pair(L"ExcludeSub");
    include = pair(L"IncludeModule");
  }
  const Set &entries(Rule rule) const {
    switch (rule) {
    case Rule::Unload:
      return unload;
    case Rule::NoRender:
      return excluded;
    case Rule::NoSub:
      return noSub;
    case Rule::Include:
      return include;
    }
    throw std::invalid_argument("Unknown rule");
  }
  Verdict check(S exe, bool restricted = false) const {
    if (restricted)
      return {Action::Protected, 0};
    auto n = key(fs::path(exe).filename().wstring());
    if (auto src = unload.hit(n))
      return {Action::Skip, src};
    if (allowOnly && !include.hit(n))
      return {Action::Skip, 0};
    if (auto src = excluded.hit(n))
      return {Action::NoRender, src};
    if (auto src = noSub.hit(n))
      return {Action::NoSub, src};
    return {Action::Eligible, allowOnly ? include.hit(n) : 0};
  }
};
} // namespace yy
