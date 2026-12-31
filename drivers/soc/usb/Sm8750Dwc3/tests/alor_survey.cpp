// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <cstdint>
#include "AlorUsbSurvey.h"

using namespace sm8750usb;
using alor::Survey;
using namespace sm8750hw;

#if defined(XNU_SOC_SM8845)
static_assert(kGccUsb30MasterRcg == 0x39034 && kGccUsb30MockUtmiRcg == 0x3904c);
static_assert(kGccUsb3PhyAux == 0x39068 && kGccUsb3PhyComAux == 0x3906c && kGccUsb3PhyPipe == 0x39070);

struct Bus {
  // Deliberately independent of the production table. No other access is allowed.
  static constexpr uint64_t addresses[] = {
    0x1fd505c, 0x1fd504c, 0x139000, 0x139004, 0x139008, 0x139018, 0x139090,
    0x139094, 0x13902c, 0x139028, 0xa60c120, 0xa60c110,
  };
  uint32_t values[12] = {1, 1, 0, 0, 1u << 16, 1, 3, 3, 1, 1, 0x33322000, 0x3000};
  unsigned count = 0, fail = 12;
  bool operator()(uint64_t addr, uint32_t &value) {
    assert(count < 12 && addresses[count] == addr);
    value = values[count];
    return count++ != fail;
  }
};

int main() {
  Survey s = {};
  const char *invalid[] = {
    nullptr, "", " ", "sm8750-usb", "sm8750-usb=0", "sm8750-usb=2", "sm8750-usb=01",
    "sm8750-usb=1x", "sm8750-usb=4294967297", "sm8750-usb =1", "sm8750-usb=1 sm8750-usb",
    "sm8750-usb=1\tsm8750-usb=0", "sm8750-usb=2 sm8750-usb=1", "sm8750-usb=1 sm8750-usb=1",
    "sm8750-usb-shell=1", "-sm8750-usb=1", "xsm8750-usb=1",
  };
  for (auto args : invalid) {
    Bus b;
    if (alor::requested(args)) s.sample(b);
    assert(!b.count);
  }
  assert(alor::requested("sm8750-usb=1"));
  assert(alor::requested(" -v\tsm8750-usb=1  sm8750-usb-net=1\t"));
  for (unsigned i = 0; i < 12; ++i) {
    Bus b;
    b.fail = i;
    assert(s.sample(b) == Survey::NoMap && b.count == i + 1);
    Bus lost;
    lost.values[i] = ~0u;
    assert(s.sample(lost) == (i < 10 ? Survey::Gated : Survey::UnknownCore));
    assert(lost.count == (i < 10 ? 10 : i + 1));
  }
  for (unsigned i = 2; i < 10; ++i) {
    Bus b;
    b.values[i] = i < 4 ? 1u : 0;
    if (i == 4) b.values[3] = 1u << 31; // Erhai's PWR_ON alone is insufficient
    assert(s.sample(b) == Survey::Gated && b.count == 10);
    if (i < 5) continue;
    Bus halted;
    halted.values[i] = 0x80000001;
    assert(s.sample(halted) == Survey::Gated && halted.count == 10);
  }
  Bus unknown;
  unknown.values[10] = 0;
  assert(s.sample(unknown) == Survey::UnknownCore && unknown.count == 11);
  uint32_t ids[] = {0x55331000, 0x33311000, 0x33322000};
  for (auto id : ids) {
    for (unsigned role = 0; role < 4; ++role) {
      Bus b;
      b.values[10] = id;
      b.values[11] = role << 12;
      assert(s.sample(b) == Survey::Configured && b.count == 12 && s.id == id && dwc3::roleOf(s.gctl) == role);
      assert(s.ref2 == 1 && s.ref3 == 1 && s.master == 1 && s.iface == 3 && s.bus == 3);
    }
  }
}
#else
static_assert(kGccUsb30MasterRcg == 0x39030 && kGccUsb30MockUtmiRcg == 0x39048);
static_assert(kGccCfgNocUsb3Axi == 0x3908c && kGccAggreUsb3Axi == 0x39090);
static_assert(kGccUsb3PhyAux == 0x39064 && kGccUsb3PhyComAux == 0x39068 && kGccUsb3PhyPipe == 0x3906c);
static_assert(kTcsrUsb2ClkRef == 0xf206008 && kTcsrUsb3ClkRef == 0xf207008);
int main() {}
#endif
