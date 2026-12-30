#pragma once
#include "config.hpp"
#ifdef YY_MACTYPE_X64
#include "mactype_profile.hpp"
#endif
namespace yy {
inline fs::path folder() {
  wchar_t path[32768];
  auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, 32768);
  if (!n || n >= 32768)
    throw std::runtime_error("Missing LOCALAPPDATA");
#ifdef YY_MACTYPE_X64
  return fs::path(path) / L"YeyeType.x64";
#else
  return fs::path(path) / L"YeyeType";
#endif
}
inline fs::path selected(const fs::path &dir, const Ini &ini) {
  fs::path relative =
      ini.get(L"General", L"AlternativeFile", L"ini\\Default.ini");
  relative = relative.lexically_normal();
  if (relative.has_root_path() ||
      key(relative.parent_path().wstring()) != L"ini" ||
      relative.filename().wstring().find(L':') != S::npos)
    throw std::runtime_error("Invalid profile path");
  auto p = fs::weakly_canonical(dir / relative);
  if (p.parent_path() != fs::weakly_canonical(dir / L"ini") ||
      key(p.extension()) != L".ini")
    throw std::runtime_error("Invalid profile");
  return p;
}

// A single-instance manager creates this before loading any user files and
// clears it after the window starts. Failure leaves evidence for the next run.
struct StartupCheck {
  fs::path marker;
  bool interrupted = false;
  explicit StartupCheck(const fs::path &dir) {
    if (dir.empty())
      return;
    fs::create_directories(dir);
    marker = dir / L"startup.pending";
    interrupted = fs::is_regular_file(marker);
    std::ofstream file(marker, std::ios::binary | std::ios::trunc);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << "YeyeType startup\n";
    file.close();
  }
  void complete() const {
    if (!marker.empty())
      fs::remove(marker);
  }
};

struct Controller {
  fs::path dir;
#ifdef YY_MACTYPE_X64
  mac::Source backend;
  void connect(const fs::path &location) {
    mac::Source source;
    auto config=source.connect(dir,location);
    auto profile=Ini::read(source.readPath(config));
    if(source.external.empty() && !backend.external.empty() &&
       source.install==backend.install && fs::is_regular_file(backend.externalLink) &&
       key(fs::canonical(backend.externalLink))==key(backend.external)) {
      source.external=backend.external;
      source.externalLink=backend.externalLink;
      source.externalName=backend.externalName;
    }
    std::vector<S> files;
    for(const auto &entry:fs::recursive_directory_iterator(source.profiles,fs::directory_options::skip_permission_denied))
      if(entry.is_regular_file() && !entry.is_symlink() && key(entry.path().extension())==L".ini")
        files.push_back(entry.path().lexically_relative(source.profiles).wstring());
    if(!source.external.empty()) {
      while (std::find(files.begin(),files.end(),source.externalName)!=files.end())
        source.externalName=L"@"+source.externalName;
      files.push_back(source.externalName);
    }
    std::sort(files.begin(), files.end());
    backend=std::move(source);
    global=std::move(config);
    active=draft=std::move(profile);
    choices=std::move(files);
    history.clear();
  }
#endif
  fs::path recoveryCopy, bundledProfiles;
  Ini global, active, draft;
  std::vector<Ini> history;
  std::vector<S> choices;
  explicit Controller(fs::path seed, fs::path user = folder(),
                      bool interrupted = false)
      : dir(user), bundledProfiles(seed / L"ini") {
    fs::create_directories(dir / L"ini");
    auto config = dir / L"MacType.ini";
    fs::copy_file(seed / L"MacType.ini", config,
                  fs::copy_options::skip_existing);
    bool recover = interrupted;
    try {
      global = Ini::read(config);
    } catch (const std::runtime_error &) {
      recover = true;
      try {
        global = Ini::read(config.wstring() + L".bak");
      } catch (const std::runtime_error &) {
        global = Ini::read(seed / L"MacType.ini");
      }
    }
    for (const auto &item : fs::directory_iterator(seed / L"ini")) {
      auto file = item.path().filename();
      if (item.is_regular_file() && key(file.extension()) == L".ini" &&
          !global.number(L"RenamedProfiles", file.wstring(), 0))
        fs::copy_file(item.path(), dir / L"ini" / file,
                      fs::copy_options::skip_existing);
    }
    fs::path damaged;
    if (!interrupted) {
      try {
        damaged = path();
        active = Ini::read(damaged);
        damaged.clear();
      } catch (const std::runtime_error &) {
        recover = true;
      }
    }
    if (recover) {
      // Preserve the failed input byte for byte, including any existing .bak.
      // Never replace the selected profile. Use a separate recovery profile
      // when its content or path is suspect.
      auto stamp = std::to_wstring(GetTickCount64()) + L"-" +
                   std::to_wstring(GetCurrentProcessId());
      recoveryCopy = dir / (L"MacType.ini.recovery-" + stamp);
      fs::copy_file(config, recoveryCopy);
      if (active.lines.empty()) {
        if (!damaged.empty()) {
          try {
            active = Ini::read(damaged.wstring() + L".bak");
          } catch (const std::runtime_error &) {
          }
        }
        if (active.lines.empty())
          active = Ini::read(seed / L"ini/Default.ini");
        auto name = L"Recovery-" + stamp + L".ini";
        auto output = dir / L"ini" / name;
        if (fs::exists(output))
          throw std::runtime_error("Recovery name conflict");
        active.save(output);
        global.set(L"General", L"AlternativeFile", L"ini\\" + name);
      }
      global.set(L"YeyeType", L"Enabled", L"0");
      global.save(config, Ini::Backup::Preserve);
    }
    draft = active;
    for (auto &item : fs::directory_iterator(dir / L"ini"))
      if (item.is_regular_file() && key(item.path().extension()) == L".ini")
        choices.push_back(item.path().filename().wstring());
    std::sort(choices.begin(), choices.end());
  }
  fs::path path() const {
#ifdef YY_MACTYPE_X64
    if (!backend.install.empty()) return backend.selected(global);
#endif
    return selected(dir, global);
  }
  S profileName() const {
#ifdef YY_MACTYPE_X64
    if (!backend.external.empty() && key(path())==key(backend.external))
      return backend.externalName;
    if (!backend.install.empty())
      return path().lexically_relative(fs::canonical(backend.install/L"ini")).wstring();
#endif
    return path().filename().wstring();
  }
  bool flag(S k, bool d = false) const {
    return global.number(L"YeyeType", k, d) != 0;
  }
  bool dirty() const { return active.lines != draft.lines; }
  void cleanOnly() const {
    if (dirty())
      throw std::runtime_error("Unsaved changes");
  }
  void write(Ini g) {
#ifdef YY_MACTYPE_X64
    if (!backend.install.empty()) backend.commit(global,g);
    else
#endif
      g.save(dir / L"MacType.ini");
    global = std::move(g);
  }
  void setting(S k, int v) {
    auto g = global;
    g.set(L"YeyeType", k, std::to_wstring(v));
    write(g);
  }
  void select(S name) {
    if (std::find(choices.begin(), choices.end(), name) == choices.end())
      throw std::invalid_argument("Invalid profile");
    auto g = global;
    g.set(L"General", L"AlternativeFile", L"ini\\" + name);
#ifdef YY_MACTYPE_X64
    if (!backend.external.empty() && name==backend.externalName)
      g.set(L"General", L"AlternativeFile",backend.external.wstring());
    auto p = Ini::read(backend.install.empty() ? selected(dir,g) : backend.readPath(g));
#else
    auto p = Ini::read(selected(dir, g));
#endif
    write(g);
    draft = active = p;
    history.clear();
  }
  void edit(Ini next) {
    if (next.lines == draft.lines)
      return;
    if (history.size() >= 100)
      history.erase(history.begin());
    history.push_back(draft);
    draft = std::move(next);
  }
  void undo() {
    if (!history.empty()) {
      draft = history.back();
      history.pop_back();
    } else
      draft = active;
  }
  // A built-in profile has an immutable shipped INI. Copies and imports
  // get their own baseline, never the rotating .bak used by rollback.
  Ini defaults() const {
    auto name = profileName();
    for (auto &source : {dir / L"defaults" / name, bundledProfiles / name})
      if (fs::is_regular_file(source))
        return Ini::read(source);
    return active;
  }
  void save() {
    auto file = path();
#ifdef YY_MACTYPE_X64
    if (!backend.install.empty() && Ini::read(file).lines != active.lines)
      throw std::runtime_error("MacType profile changed");
#endif
    auto snapshot = dir / L"defaults" / profileName();
    if (!fs::exists(bundledProfiles / profileName()) && !fs::exists(snapshot)) {
      fs::create_directories(snapshot.parent_path());
      active.save(snapshot, Ini::Backup::Preserve);
    }
    draft.save(file);
    active = draft;
    history.clear();
  }
  struct NameConflict : std::runtime_error {
    NameConflict() : std::runtime_error("Name already used") {}
  };
  static S profileFile(S name) {
    name = trim(name);
    if (key(name).ends_with(L".ini"))
      name.resize(name.size() - 4);
    if (name.empty() || name.size() > 96 ||
        name.find_first_of(L"\\/:*?\"<>|;=\r\n") != S::npos ||
        name.ends_with(L'.') || name.ends_with(L' '))
      throw std::invalid_argument("Invalid name");
    auto base = key(name.substr(0, name.find(L'.')));
    if (base == L"con" || base == L"prn" || base == L"aux" || base == L"nul" ||
        (base.size() == 4 &&
         (base.starts_with(L"com") || base.starts_with(L"lpt")) &&
         base.back() >= L'0' && base.back() <= L'9'))
      throw std::invalid_argument("Reserved name");
    return name + L".ini";
  }
  void saveNamed(S input, bool copy) {
    auto name = profileFile(input);
    const auto from = path();
    auto file = from.parent_path() / name;
    auto old = profileName();
#ifdef YY_MACTYPE_X64
    if (!backend.install.empty()) {
      if (Ini::read(from).lines != active.lines)
        throw std::runtime_error("MacType profile changed");
      if (!backend.external.empty() && old==backend.externalName) {
        if (!copy) {
          if (name!=from.filename()) throw std::invalid_argument("Use Save As for external files");
          save();
          return;
        }
        file = backend.install / L"ini" / name;
      } else name = (fs::path(old).parent_path() / name).wstring();
    }
#endif
    if (!copy && old == name) {
      save();
      return;
    }
    if (fs::exists(file) && (copy || key(name) != key(old)))
      throw NameConflict();
    auto g = global;
    g.set(L"General", L"AlternativeFile", L"ini\\" + name);
    if (!copy && key(name) != key(old))
      g.set(L"RenamedProfiles", old, L"1");
    g.eraseField(L"RenamedProfiles", name);
    auto p = draft;
    p.set(L"General", L"Name", file.stem().wstring());
    // Capture before moving the selected file. A rename keeps its origin;
    // Save As starts a new profile using the values being saved.
    const auto baseline = copy ? p : defaults();
    auto snapshot = dir / L"defaults" / name;
    fs::create_directories(snapshot.parent_path());
    auto next = choices;
    if (!copy)
      std::erase_if(next,
                    [&](const S &entry) { return key(entry) == key(old); });
    next.push_back(name);
    std::sort(next.begin(), next.end());
    // Never replace another profile. Keep the previous file as the undo
    // backup and roll the rename back if publishing the selection fails.
    if (copy ? !CopyFileW(from.c_str(), file.c_str(), TRUE)
             : !MoveFileW(from.c_str(), file.c_str())) {
      auto error = GetLastError();
      if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS)
        throw NameConflict();
      throw std::system_error(error, std::system_category());
    }
    bool saved = false;
    try {
      p.save(file, copy ? Ini::Backup::Preserve : Ini::Backup::Previous);
      saved = true;
      baseline.save(snapshot, Ini::Backup::Preserve);
      write(std::move(g));
    } catch (...) {
      if (copy)
        fs::remove(file);
      else {
        if (saved)
          fs::copy_file(file.wstring() + L".bak", file,
                        fs::copy_options::overwrite_existing);
        fs::rename(file, from);
      }
      throw;
    }
    choices.swap(next);
    active = draft = std::move(p);
    history.clear();
  }
  void saveAs(S name) { saveNamed(std::move(name), true); }
  void renameProfile(S name) { saveNamed(std::move(name), false); }
  bool rule(S exe, bool local, bool add, Rule type = Rule::Unload) {
    if (local) {
      cleanOnly();
      auto p = active;
      if (!p.setRule(type, exe, add))
        return false;
#ifdef YY_MACTYPE_X64
      if (!backend.install.empty() && Ini::read(path()).lines != active.lines)
        throw std::runtime_error("MacType profile changed");
#endif
      p.save(path());
      active = draft = p;
      history.clear();
    } else {
      auto g = global;
      if (!g.setRule(type, exe, add))
        return false;
      write(g);
    }
    return true;
  }
  Policy policy() const { return Policy(global, active, flag(L"AllowOnly")); }
};
} // namespace yy
