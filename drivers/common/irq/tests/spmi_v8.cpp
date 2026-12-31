// SPDX-License-Identifier: BSD-2-Clause-Patent
// Literal bus 0 addresses from alor.dtsi, command and PIC from spmi-pmic-arb.c.
#include <cassert>
#include <map>
#include "Sm8750SpmiObserver.h"
#include "Sm8750PmicIrq.h"
#include "Sm8750Irq.h"

using namespace sm8750spmi;
static_assert(kSpmiCore == 0xc400000 && kSpmiCoreBytes == 0xb000);
static_assert(kSpmiCnfg == 0xc42a000 && kSpmiCnfgBytes == 0x8000);
static_assert(kSpmiObsv == 0xc4c0000 && kSpmiObsvBytes == 0x40000 && kSpmiMaxApids == 8192);
static_assert(sm8750pmic::kChannels == 0xc900000 && sm8750pmic::kChannelBytes == 0x200);
static_assert(sm8750pmic::kAccEnable == 0x100 && sm8750pmic::kIrqStatus == 0x104 && sm8750pmic::kIrqClear == 0x108);
static_assert(sm8750irq::kPdcSpiCfg == 0x179600f0 && sm8750irq::kPdcSpiCfgBytes == 0xf8);

struct Bus {
  std::map<uint32_t, uint32_t> core, owners;
  unsigned commands = 0;
  static uint32_t rd(void *p, Window w, uint32_t off)
  {
    auto &bus = *static_cast<Bus *>(p);
    if (w == Window::core) return bus.core.at(off);
    if (w == Window::cnfg) return bus.owners.at(off);
    assert(off == 0x3ffc8 || off == 0x3ffd8);
    return off == 0x3ffc8 ? 1 : 0x80;
  }
  static void wr(void *p, Window w, uint32_t off, uint32_t cmd)
  {
    assert(w == Window::obsv && off == 0x3ffc0 && cmd == 0x08000100);
    ++static_cast<Bus *>(p)->commands;
  }
};

int main()
{
  Bus bus;
  Io io{&bus, Bus::rd, Bus::wr, [](void *, unsigned) { assert(false); }};
  bus.core[4] = 0x80001fff;
  for (uint32_t v : {0x70000000u, ~0u, 0u}) {
    bus.core[0] = v;
    const auto a = spmiArbiter(io);
    assert(!a.count && !a.v7);
  }
  bus.core[0] = 0x80010000;
  bus.core[4] = ~0u;
  assert(!spmiArbiter(io).count);
  bus.core[4] = 0x80001fff;
  auto a = spmiArbiter(io);
  assert(!a.v7 && a.count == 8191);
  bus.core[0xaff8] = 0x80001013;
  bus.owners[0x7ff8] = 3;
  assert(spmiPpid(spmiMap(io, 8190)) == 0x1013 && spmiOwner(io, 8190) == 3);
  uint8_t level = 0;
  assert(spmiRead8(io, 8190, 0x10, &level) == ReadResult::ok && level == 0x80);
  for (int id : {-1, 8192}) assert(spmiRead8(io, id, 0x10, &level) == ReadResult::error);
  assert(bus.commands == 1);
  using namespace sm8750irq;
  assert(pdcSpi(kPdcSpmiArbiter) == 746 && pdcSpi(38) == -1 && pdcSpi(56) == -1);
  assert(pdcSpi(182) == 506 && pdcSpi(189) == -1);
}
