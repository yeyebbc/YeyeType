// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.hpp"

namespace yy::mac {
// Inspect the PE header without loading any third-party code.
inline bool x64Library(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  IMAGE_DOS_HEADER dos{};
  DWORD signature{};
  IMAGE_FILE_HEADER header{};
  return in.read(reinterpret_cast<char *>(&dos), sizeof dos) &&
         dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew >= sizeof dos &&
         in.seekg(dos.e_lfanew) &&
         in.read(reinterpret_cast<char *>(&signature), sizeof signature) &&
         signature == IMAGE_NT_SIGNATURE &&
         in.read(reinterpret_cast<char *>(&header), sizeof header) &&
         header.Machine == IMAGE_FILE_MACHINE_AMD64 && (header.Characteristics & IMAGE_FILE_DLL);
}
inline bool installed(const fs::path &dir) {
  std::error_code ec;
  return dir.is_absolute() && fs::is_regular_file(dir / L"MacWiz.exe", ec) &&
         x64Library(dir / L"MacType64.dll") &&
         fs::is_directory(dir / L"ini", ec);
}

inline std::vector<fs::path> candidates() {
  std::vector<fs::path> paths;
  for (auto env : {L"ProgramW6432", L"ProgramFiles", L"ProgramFiles(x86)", L"LOCALAPPDATA"}) {
    wchar_t buf[32768]{};
    auto n = GetEnvironmentVariableW(env, buf, 32768);
    if (!n || n >= 32768) continue;
    for (auto sub : {L"MacType", L"Programs\\MacType"}) {
      auto dir = fs::path(buf) / sub;
      paths.push_back(dir);
    }
  }
  for (auto root : {HKEY_LOCAL_MACHINE,HKEY_CURRENT_USER})
    for (auto view : {KEY_WOW64_64KEY,KEY_WOW64_32KEY}) {
      HKEY list{};
      if (RegOpenKeyExW(root, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall",
                        0, KEY_READ | view, &list)) continue;
      wchar_t name[256]{};
      for (DWORD i=0;;++i) {
        DWORD length = std::size(name);
        if (RegEnumKeyExW(list,i,name,&length,nullptr,nullptr,nullptr,nullptr)) break;
        wchar_t value[2048]{};
        DWORD size=sizeof(value);
        if (RegGetValueW(list,name,L"DisplayName",RRF_RT_REG_SZ,nullptr,value,&size)
            || !key(value).starts_with(L"mactype")) continue;
        size=sizeof(value);
        if (!RegGetValueW(list,name,L"InstallLocation",RRF_RT_REG_SZ,nullptr,value,&size)
            && fs::path(value).is_absolute()) {
          paths.emplace_back(value);
        } else {
          size=sizeof(value);
          if (!RegGetValueW(list,name,L"UninstallString",RRF_RT_REG_SZ,nullptr,value,&size)) {
            S command=trim(value);
            if (command.starts_with(L"\""))
              command=command.substr(1,command.find(L'\"',1)-1);
            auto exe=fs::path(command);
            if (exe.is_absolute() && key(exe.filename()).starts_with(L"unins"))
              paths.push_back(exe.parent_path());
          }
        }
      }
      RegCloseKey(list);
    }
  return paths;
}
enum class Plan { Install, Reuse, Repair };
struct Detection {
  Plan plan = Plan::Install;
  fs::path path;
};
inline Detection detect(const std::vector<fs::path> &paths) {
  Detection partial;
  for (const auto &dir : paths) {
    if (!dir.is_absolute()) continue;
    if (installed(dir)) return {Plan::Reuse,dir};
    std::error_code ec;
    for (auto file : {L"MacType.ini", L"MacType64.dll", L"MacWiz.exe", L"ini"})
      if (fs::exists(dir/file,ec) || ec) {
        partial={Plan::Repair,dir};
        break;
      }
  }
  return partial;
}
inline fs::path locate() {
  auto found=detect(candidates());
  if (found.plan==Plan::Reuse) return found.path;
  return {};
}

// All aliases live in the manager's directory. Never move, replace or
// populate the backend's files when connecting. A direct path is equivalent
// on systems without symbolic-link privileges.
inline fs::path alias(const fs::path &link, const fs::path &original, bool directory) {
  std::error_code ec;
  auto state=fs::symlink_status(link,ec);
  if (state.type()==fs::file_type::not_found) {
    DWORD flags=directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    if (!CreateSymbolicLinkW(link.c_str(),original.c_str(),
          flags | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
      return original;
  }
  if (fs::is_symlink(link,ec) && fs::read_symlink(link,ec)==original && !ec)
    return link;
  return original;
}

inline Ini sectionFilter(const Ini &ini, bool local) {
  Ini result;
  bool keep=!local;
  for (auto &line:ini.lines) {
    auto h=header(line);
    if (!h.empty()) keep=(h==L"yeyetype" || h==L"renamedprofiles")==local;
    if (keep) result.lines.push_back(line);
  }
  return result;
}

struct Source {
  fs::path install, config, profiles, preferences;
  fs::path external, externalLink;
  S externalName;
  Ini original;
  bool linked() const {
    return !install.empty() && config.parent_path()!=install && profiles.parent_path()!=install &&
           (external.empty() || externalLink!=external);
  }
  fs::path resolve(const Ini &global) const {
    fs::path rel=global.get(L"General",L"AlternativeFile");
    if(rel.empty()) rel=L"ini\\Default.ini";
    if(rel.has_root_name() && !rel.is_absolute())
      throw std::runtime_error("Ambiguous profile path");
    if(rel.is_relative()) rel=install/rel;
    if (rel.native().starts_with(L"\\\\") || rel.relative_path().native().find(L':')!=S::npos ||
        key(rel.extension())!=L".ini" || key(rel.filename())==L"mactype.ini")
      throw std::runtime_error("Invalid MacType profile");
    auto path=fs::weakly_canonical(rel);
    if(key(path.extension())!=L".ini" || key(path)==key(fs::canonical(config)))
      throw std::runtime_error("Invalid MacType profile target");
    return path;
  }
  fs::path readPath(const Ini &global) const {
    auto path=resolve(global);
    auto name=path.lexically_relative(fs::canonical(install/L"ini"));
    if(name.empty() || *name.begin()==L"..") {
      if(external.empty() || key(path)!=key(external) ||
         key(fs::canonical(externalLink))!=key(external))
        throw std::runtime_error("MacType custom profile changed");
      return externalLink;
    }
    auto actual=fs::weakly_canonical(profiles/name);
    if(key(actual)!=key(path)) throw std::runtime_error("MacType link changed");
    return profiles/name;
  }
  fs::path selected(const Ini &global) const {
    // Save to the resolved file, never rename a temporary file over an alias.
    return fs::canonical(readPath(global));
  }
  Ini connect(const fs::path &user,const fs::path &dir) {
    install=fs::canonical(dir);
    auto local=user/L"MacType";
    fs::create_directories(local);
    config=alias(local/L"MacType.ini",install/L"MacType.ini",false);
    profiles=alias(local/L"ini",install/L"ini",true);
    preferences=user/L"Preferences.ini";
    original=Ini::read(config);
    // Only the file explicitly selected by MacType can come from outside
    // the scheme directory. Do not expose its siblings or use .. for backups.
    auto active=resolve(original);
    auto relative=active.lexically_relative(fs::canonical(install/L"ini"));
    if(relative.empty() || *relative.begin()==L"..") {
      if(!fs::is_regular_file(active) || Ini::read(active).rows(L"General").empty())
        throw std::runtime_error("Invalid external MacType profile");
      external=active;
      externalName=(fs::path(L"@custom")/active.filename()).wstring();
      auto links=local/L"Custom";
      fs::create_directories(links);
      externalLink=alias(links/active.filename(),active,false);
    }
    auto merged=sectionFilter(original,false);
    if(fs::is_regular_file(preferences)) {
      auto prefs=sectionFilter(Ini::read(preferences),true);
      merged.lines.insert(merged.lines.end(),prefs.lines.begin(),prefs.lines.end());
    }
    return merged;
  }
  void commit(const Ini &before,const Ini &after) {
    auto next=sectionFilter(after,false);
    if(next.lines!=sectionFilter(before,false).lines) {
      auto dest=fs::canonical(install/L"MacType.ini");
      if(Ini::read(dest).lines!=original.lines)
        throw std::runtime_error("MacType settings changed");
      auto preserved=sectionFilter(original,true);
      next.lines.insert(next.lines.end(),preserved.lines.begin(),preserved.lines.end());
      next.save(dest);
      original=std::move(next);
    }
    auto prefs=sectionFilter(after,true);
    if(prefs.lines!=sectionFilter(before,true).lines)
      prefs.save(preferences);
  }
};
} // namespace yy::mac
