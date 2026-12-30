#include "calibration.hpp"
#include "system_profile.hpp"
#include <iostream>
using namespace yy;
using namespace yy::desktop;
#define VERIFY(x)                                                              \
  if (!(x))                                                                    \
  throw std::runtime_error(#x)
struct Fake {
  Settings v;
  int writes = 0, failAt = 0;
  Settings read() { return v; }
  void write(UINT k, UINT x) {
    if (++writes == failAt)
      throw std::runtime_error("test");
    if (k == SPI_SETFONTSMOOTHING)
      v.enabled = x;
    else if (k == SPI_SETFONTSMOOTHINGTYPE)
      v.type = x;
    else if (k == SPI_SETFONTSMOOTHINGCONTRAST) {
      VERIFY(v.enabled && v.type == 2);
      v.contrast = x;
    } else
      throw std::runtime_error("unknown setting");
  }
};
struct MockDisplay {
  Values values;
  int fail = -1;
  Values read() { return values; }
  void notify() {}
  void put(size_t i, DWORD v) {
    if (i == fail)
      throw std::runtime_error("Display test");
    values[i] = v;
  }
};
void testDisplay(fs::path path) {
  Calibration store{path};
  Values original = {1200, 50, 100, 100}, custom = {1500, 100, 100, 100};
  MockDisplay device{original};
  Ini profile;
  profile.set(L"DirectWrite", L"GammaValue", L"1.5");
  VERIFY(mapped(profile) == custom);
  profile.set(L"General", L"AntiAliasMode", L"1");
  VERIFY(mapped(profile)[3] == 0);
  store.apply(device, custom);
  VERIFY(device.values == custom);
  store.apply(device, {1800, 150, 150, 70});
  VERIFY(store.restore(device) && device.values == original);
  device.fail = 1;
  bool failed = false;
  try {
    store.apply(device, custom);
  } catch (...) {
    failed = true;
  }
  VERIFY(failed && device.values == original);
  device.fail = -1;
  store.restore(device);
  device.values.fill(absent);
  auto base = device.values;
  store.apply(device, custom);
  VERIFY(store.restore(device) && device.values == base);
  store.apply(device, custom);
  device.values[0] = 1600;
  VERIFY(!store.restore(device) && device.values[0] == 1600);
  device.values = custom;
  VERIFY(store.restore(device));
}
int main() try {
  auto path =
      fs::path(L"test-snapshot-" + std::to_wstring(GetTickCount64()) + L".ini");
  testDisplay(path);
  const Values start{1200, 50, 100, 100}, test{2200, 220, 220, 30};
  const Settings os{1, 2, 1000};
  MockDisplay panel{start};
  Fake machine{os};
  auto alt = path.wstring() + L".screen";
  SystemProfile combined{{alt}, {path}};
  machine.failAt = 1;
  bool caughtFailure = false;
  try {
    combined.apply(panel, machine, test);
  } catch (...) {
    caughtFailure = true;
  }
  VERIFY(caughtFailure && panel.values == start && machine.v == os);
  VERIFY(combined.restore(panel, machine));
  machine.failAt = 0;
  combined.apply(panel, machine, test);
  VERIFY(panel.values == test && machine.v.contrast == 2200);
  VERIFY(combined.restore(panel, machine) && panel.values == start &&
         machine.v == os);
  fs::remove(alt + L".bak");
  Snapshot snapshot{path};
  for (UINT on : {0, 1})
    for (UINT mode : {1, 2}) {
      Settings base{on, mode, 1400};
      Fake system{base};
      Settings next{1, 2, 2000};
      snapshot.apply(system, next);
      VERIFY(system.read() == next);
      int n = system.writes;
      snapshot.apply(system, next);
      VERIFY(n == system.writes);
      snapshot.apply(system, {1, 1, 2000});
      VERIFY(snapshot.restore(system));
      VERIFY(system.read() == base);
      VERIFY(!snapshot.available());
      for (int i = 1; i <= n; i++) {
        Fake fail{base, 0, i};
        bool caught = false;
        try {
          snapshot.apply(fail, next);
        } catch (...) {
          caught = true;
        }
        VERIFY(caught && fail.read() == base);
        VERIFY(snapshot.restore(fail));
      }
    }
  Fake f{{1, 2, 1000}};
  snapshot.apply(f, {1, 2, 1700});
  f.v.contrast = 1550;
  VERIFY(!snapshot.restore(f));
  VERIFY(f.v.contrast == 1550);
  snapshot.apply(f, {1, 2, 2000});
  VERIFY(snapshot.restore(f) && f.v.contrast == 1550);
  bool invalid = false;
  try {
    change(f, {1, 2, 3000});
  } catch (...) {
    invalid = true;
  }
  VERIFY(invalid && f.v.contrast == 1550);
  fs::remove(path.wstring() + L".bak");
  std::cout << "Windows smoothing transaction tests passed\n";
  return 0;
} catch (std::exception const &e) {
  std::cerr << e.what();
  return 1;
}
