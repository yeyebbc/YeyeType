// Run explicitly on a desktop. Never registered as a CTest.
#include "calibration.hpp"
#include "renderer.hpp"
#include "system_profile.hpp"
#include <array>
#include <dwrite_1.h>
#include <iostream>
#include <objbase.h>
#include <process.h>
#include <shlobj.h>
using Pixels = std::array<DWORD, 520 * 52>;
bool sample(Pixels &out) {
  HDC dc = CreateCompatibleDC(nullptr);
  if (!dc)
    return false;
  BITMAPINFO info{};
  auto &h = info.bmiHeader;
  h.biSize = sizeof h;
  h.biWidth = 520;
  h.biHeight = -52;
  h.biPlanes = 1;
  h.biBitCount = 32;
  void *bits = nullptr;
  auto dib = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
  HFONT font =
      CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                  0, 0, DEFAULT_QUALITY, 0, L"Segoe UI");
  const wchar_t text[] = L"Windows Explorer   Start   Notepad  0123456789";
  bool ok = font && dib && SelectObject(dc, dib) && SelectObject(dc, font) &&
            PatBlt(dc, 0, 0, 520, 52, WHITENESS) &&
            TextOutW(dc, 4, 6, text, ARRAYSIZE(text) - 1);
  if (ok) {
    GdiFlush();
    memcpy(out.data(), bits, sizeof(out));
  }
  DeleteDC(dc);
  DeleteObject(dib);
  DeleteObject(font);
  return ok;
}
int diff(const Pixels &x, const Pixels &y) {
  int d = 0;
  for (int i = 0; i < (int)x.size(); i++)
    d += ((x[i] ^ y[i]) & 0xffffff) != 0;
  return d;
}
using namespace yy::desktop;
void print(Settings s) {
  std::cout << "SPI enabled=" << s.enabled << " type=" << s.type
            << " contrast=" << s.contrast;
  IDWriteFactory *f = nullptr;
  if (SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED,
                                    __uuidof(IDWriteFactory),
                                    (IUnknown **)&f))) {
    IDWriteRenderingParams *p = nullptr;
    if (SUCCEEDED(f->CreateRenderingParams(&p))) {
      std::cout << " DWrite gamma=" << p->GetGamma()
                << " contrast=" << p->GetEnhancedContrast()
                << " level=" << p->GetClearTypeLevel()
                << " geometry=" << p->GetPixelGeometry();
      IDWriteRenderingParams1 *p1 = nullptr;
      if (SUCCEEDED(p->QueryInterface(IID_PPV_ARGS(&p1)))) {
        std::cout << " grayscale=" << p1->GetGrayscaleEnhancedContrast();
        p1->Release();
      }
      p->Release();
    }
    f->Release();
  }
  std::cout << std::endl;
}
int renderFresh(const yy::fs::path &name) {
  if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
    return 4;
  std::ofstream f(name, std::ios::binary);
  f.exceptions(std::ios::failbit | std::ios::badbit);
  for (auto backend : {yy::Backend::DirectWrite, yy::Backend::Direct2D})
    for (bool zh : {false, true}) {
      auto img =
          yy::render({}, backend, zh ? L"Microsoft YaHei UI" : L"Segoe UI",
                     zh ? L"文件资源管理器 开始菜单 记事本"
                        : L"Windows Explorer  Start  Notepad",
                     17, false);
      f.write((const char *)img.pixels.data(), img.pixels.size() * 4);
    }
  CoUninitialize();
  return 0;
}
int displayTest(const yy::fs::path &profile) {
  auto ini = yy::Ini::read(profile);
  UserDisplay d{screen()};
  auto original = d.read();
  auto next = mapped(ini);
  std::cout << yy::fs::path(d.id).string() << std::endl;
  Calibration backup{L"trial-display.ini"};
  if (backup.available())
    throw std::runtime_error("Previous trial left a backup");
  wchar_t file[32768];
  if (!GetModuleFileNameW(nullptr, file, 32768))
    return 5;
  auto capture = [&](const wchar_t *output) {
    if (_wspawnl(_P_WAIT, file, L"DesktopProbe.exe", L"--capture", output,
                 nullptr))
      throw std::runtime_error("New test process failed");
  };
  capture(L"before.bgra");
  backup.apply(d, next);
  try {
    capture(L"applied.bgra");
  } catch (...) {
    backup.restore(d);
    throw;
  }
  if (original != next && (!backup.restore(d) || original != d.read()))
    throw std::runtime_error("Check display restoration");
  capture(L"restored.bgra");
  std::ifstream a("before.bgra", std::ios::binary),
      b("applied.bgra", std::ios::binary), c("restored.bgra", std::ios::binary);
  bool passed = true;
  for (auto name : {"DWrite Latin", "DWrite CJK", "D2D Latin", "D2D CJK"}) {
    std::array<DWORD, 500 * 46> x, y, z;
    if (!a.read((char *)x.data(), sizeof x) ||
        !b.read((char *)y.data(), sizeof y) ||
        !c.read((char *)z.data(), sizeof z))
      return 4;
    int diff = 0;
    for (int i = 0; i < x.size(); i++)
      diff += x[i] != y[i];
    std::cout << name << " changed=" << diff << " restored=" << (x == z)
              << std::endl;
    passed &= x == z && (original == next || diff > 0);
  }
  return passed ? 0 : 1;
}
// Time-limited user-session trial for inspecting existing windows.
// No application restarts or forced refresh of unrelated windows.
int preview(const yy::fs::path &filename) {
  const auto profile = yy::Ini::read(filename);
  UserDisplay d{screen()};
  Windows sys{false};
  Calibration backup{L"preview-display.ini"};
  Snapshot smoothing{L"preview-gdi.ini"};
  if (backup.available() || smoothing.available())
    throw std::runtime_error("Check previous preview snapshots first");
  const auto os = sys.read();
  const auto old = d.read();
  auto target = mapped(profile);
  SystemProfile trial{backup, smoothing};
  auto finish = [&] {
    bool ok = trial.restore(d, sys);
    std::cout << "Restored display=" << (old == d.read())
              << " GDI=" << (os == sys.read()) << std::endl;
    return ok && old == d.read() && os == sys.read();
  };
  try {
    trial.apply(d, sys, target);
    std::cout << "Preview ready for 120 seconds" << std::endl;
    print(sys.read());
    for (int i = 0; i < 480 && !yy::fs::exists(L"end-preview.flag"); ++i)
      Sleep(250);
  } catch (...) {
    finish();
    throw;
  }
  return finish() ? 0 : 1;
}
// Open a fixed, project-owned test folder through the documented Shell API.
// No changes to the user's default file manager or shell associations.
int openSamples() {
  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
    return 2;
  auto dir = yy::fs::absolute("FontCheck");
  yy::fs::create_directories(dir);
  for (auto name :
       {L"YeyeType Font Sample 0123456789.txt", L"Windows File Explorer.txt",
        L"字体渲染效果对比.txt", L"清晰度对照 Aa Bb Cc.txt"}) {
    auto path = dir / name;
    if (!yy::fs::exists(path))
      std::ofstream(path) << "YeyeType 0123456789\n";
  }
  PIDLIST_ABSOLUTE folder = nullptr;
  auto hr = SHParseDisplayName((dir / L"Windows File Explorer.txt").c_str(),
                               nullptr, &folder, 0, nullptr);
  if (SUCCEEDED(hr))
    hr = SHOpenFolderAndSelectItems(folder, 0, nullptr, 0);
  CoTaskMemFree(folder);
  CoUninitialize();
  std::cout << "Shell result: " << std::hex << hr << std::endl;
  return FAILED(hr);
}
int wmain(int argc, wchar_t **argv) try {
  if (argc == 2 && yy::S(argv[1]) == L"--open-samples")
    return openSamples();
  Windows sys{false};
  auto baseline = sys.read();
  print(baseline);
  if (argc == 3 && yy::S(argv[1]) == L"--preview")
    return preview(argv[2]);
  if (argc == 3 && yy::S(argv[1]) == L"--capture")
    return renderFresh(argv[2]);
  if (argc == 3 && yy::S(argv[1]) == L"--display-test")
    return displayTest(argv[2]);
  bool standard = argc == 2 && yy::S(argv[1]) == L"--standard";
  bool persisted = argc == 2 && yy::S(argv[1]) == L"--verify-profile";
  sys.persist = persisted;
  if (!standard && !persisted &&
      (argc != 2 || yy::S(argv[1]) != L"--roundtrip"))
    return 0;
  Settings b{1, FE_FONTSMOOTHINGCLEARTYPE,
             baseline.contrast == 2200 ? 1000u : 2200u};
  if (standard)
    b = {1, FE_FONTSMOOTHINGSTANDARD, baseline.contrast};
  Pixels a{}, modified{}, restored{};
  if (!sample(a))
    return 3;
  change(sys, b);
  bool valid = sample(modified);
  print(sys.read());
  int child = 0;
  if (persisted) {
    wchar_t file[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, file, MAX_PATH))
      child = 1;
    else
      child = (int)_wspawnl(_P_WAIT, file, L"DesktopProbe.exe", nullptr);
  }
  if (sys.read() != b)
    throw std::runtime_error("Settings changed externally");
  change(sys, baseline);
  print(sys.read());
  if (!sample(restored) || !valid)
    return 3;
  std::cout << "GDI changed=" << diff(a, modified)
            << " after restore=" << diff(a, restored) << std::endl;
  return !child && sys.read() == baseline && !diff(a, restored) ? 0 : 1;
} catch (const std::exception &e) {
  std::cerr << e.what() << std::endl;
  return 1;
}
