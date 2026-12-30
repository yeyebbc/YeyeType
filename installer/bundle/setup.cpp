// SPDX-License-Identifier: GPL-3.0-only
#include "mactype_profile.hpp"
#include <bcrypt.h>
#include <shellapi.h>
#include <objbase.h>

using namespace yy;

namespace {
constexpr auto title = L"YeyeType x64";
struct Payload {
  DWORD length;
  PUCHAR bytes;
  Payload(WORD id, std::string_view expected) {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!res || !(length = SizeofResource(nullptr,res)))
      throw std::runtime_error("Missing payload");
    bytes = static_cast<PUCHAR>(LockResource(LoadResource(nullptr,res)));
    UCHAR digest[32]{};
    if (!bytes || BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,bytes,length,digest,sizeof digest)<0)
      throw std::runtime_error("Cannot verify package");
    std::string hash;
    for (auto b : digest) {
      hash.push_back("0123456789abcdef"[b >> 4]);
      hash.push_back("0123456789abcdef"[b & 15]);
    }
    if (hash != expected) throw std::runtime_error("Invalid package");
  }
  void extract(const fs::path &file) const {
    HANDLE h=CreateFileW(file.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot stage package");
    DWORD written{};
    bool ok=WriteFile(h,bytes,length,&written,nullptr) && written==length;
    CloseHandle(h);
    if(!ok) throw std::runtime_error("Incomplete write");
  }
};

struct Stage {
  fs::path dir;
  Stage() {
    GUID guid{};
    wchar_t token[40]{};
    if(FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid,token,std::size(token)))
      throw std::runtime_error("Setup ID");
    dir=fs::temp_directory_path()/(L"YeyeType-"+S(token));
    if(!fs::create_directory(dir)) throw std::runtime_error("Setup directory");
  }
  ~Stage() {
    std::error_code ec;
    for(auto file:{L"MacTypeInstaller_2025.6.9.exe",L"YeyeType-x64.msi"})
      fs::remove(dir/file,ec);
    fs::remove(dir,ec);
  }
};

DWORD run(const fs::path &program, const S &arguments, const fs::path &dir) {
  SHELLEXECUTEINFOW launch{sizeof launch};
  launch.fMask=SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  launch.lpFile=program.c_str();
  launch.lpParameters=arguments.c_str();
  launch.lpDirectory=dir.c_str();
  launch.nShow=SW_SHOWNORMAL;
  if(!ShellExecuteExW(&launch)) return GetLastError();
  if(!launch.hProcess) return ERROR_INSTALL_FAILURE;
  DWORD code=ERROR_INSTALL_FAILURE;
  if(WaitForSingleObject(launch.hProcess,INFINITE)==WAIT_OBJECT_0)
    GetExitCodeProcess(launch.hProcess,&code);
  CloseHandle(launch.hProcess);
  return code;
}
}

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR args,int) {
  const bool verify=wcscmp(args,L"--verify")==0;
  if(*args && !verify) return ERROR_INVALID_PARAMETER;
  const bool zh=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_CHINESE;
  try {
    Payload frontend(102,MSI_HASH);
    if(verify) {
      Payload original(101,MAC_HASH);
      return 0;
    }
    auto plan=mac::detect(mac::candidates());
    if(plan.plan==mac::Plan::Repair) {
      auto message=S(zh ? L"发现原有 MacType 文件，请先修复 MacType，以免覆盖配置。\n"
                        : L"Repair the existing MacType installation to protect its profiles.\n")+plan.path.wstring();
      MessageBoxW(nullptr,message.c_str(),title,MB_ICONWARNING);
      return ERROR_INSTALL_FAILURE;
    }
    bool missing=plan.plan==mac::Plan::Install;
    auto prompt=missing ? (zh ? L"安装 MacType 2025.6.9 和 YeyeType x64？"
                              : L"Install MacType 2025.6.9 and YeyeType x64?")
                        : (zh ? L"沿用已安装的 MacType，安装 YeyeType x64？"
                              : L"Use the existing MacType installation and install YeyeType x64?");
    if(MessageBoxW(nullptr,prompt,title,MB_OKCANCEL | MB_ICONQUESTION)!=IDOK)
      return ERROR_INSTALL_USEREXIT;
    Stage stage;
    auto msi=stage.dir/L"YeyeType-x64.msi";
    frontend.extract(msi);
    if(missing) {
      Payload original(101,MAC_HASH);
      auto setup=stage.dir/L"MacTypeInstaller_2025.6.9.exe";
      original.extract(setup);
      DWORD result=run(setup,L"/NORESTART",stage.dir);
      if(result) return result;
      if(mac::locate().empty()) {
        MessageBoxW(nullptr,zh ? L"未检测到 MacType x64，请检查安装结果。"
                              : L"MacType x64 was not detected. Check the installation.",title,MB_ICONWARNING);
        return ERROR_INSTALL_FAILURE;
      }
    }
    wchar_t system[MAX_PATH]{};
    auto n=GetSystemDirectoryW(system,MAX_PATH);
    if(!n || n>=MAX_PATH) return ERROR_PATH_NOT_FOUND;
    return run(fs::path(system)/L"msiexec.exe",L"/i \""+msi.wstring()+L"\" /norestart",stage.dir);
  } catch (...) {
    if(!verify) MessageBoxW(nullptr,zh ? L"无法验证或解包安装文件。"
                                       : L"Cannot verify or extract setup files.",title,MB_ICONERROR);
    return ERROR_INVALID_DATA;
  }
}
