// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO ffca9066 alor-usb.dtsi:68-98 and msm-arm-smmu-alor.dtsi:72-82.
// DWC3 has one coherent stream. Only [0x90000000,0xf0000000) is available.
#pragma once
#include <SmmuStage1Window.h>
#include "Sm8750UsbHw.h"
#include "Dwc3Gadget.h"

namespace sm8750usb::alor {
namespace s1 = sm8750smmu::stage1;
constexpr s1::WindowConfig kUsbWindow{0x90000000u, 1};
static_assert(kUsbWindow.valid() && Layout::kBytes <= kUsbWindow.windowBytes() && Layout::kBytes % s1::kPage == 0);

// Caller owns the SMMU lock across each attach/detach. The DMA and table
// allocations stay prepared while pinned, including on uncertain cleanup.
struct UsbWindow {
  s1::Plan plan{};
  uint64_t tablePa = 0;
  bool pinned = false, active = false;

  template <class Read>
  bool owns(Read rd) const {
    if (!active) return false;
    const auto &m = plan.matches[0];
    return sm8750smmu::alorStreamGroups(rd(s1::kIdr0), rd(s1::kScr0)) == plan.groups &&
           rd(s1::cba2rOffset(plan.bank)) == 1u && rd(s1::cbarOffset(plan.bank)) == s1::kCbarStage1 &&
           rd(plan.cb + s1::kCbTcr) == s1::kTcrCoherent &&
           (rd(plan.cb + s1::kCbTcr2) & 0x3801fu) == s1::tcr2For(plan.pasize) &&
           rd(plan.cb + s1::kCbMair0) == s1::kMair0Coherent &&
           rd(s1::smrOffset(m.slot)) == m.desired && (rd(s1::s2crOffset(m.slot)) & 0x300ffu) == plan.bank &&
           (rd(plan.cb + s1::kCbSctlr) & s1::kSctlrRequired) == s1::kSctlrRequired &&
           rd(plan.cb + s1::kCbTtbr0Lo) == uint32_t(tablePa) &&
           rd(plan.cb + s1::kCbTtbr0Hi) == s1::ttbrHi(tablePa, plan.bank);
  }

  template <class Hal>
  bool attach(Hal &h, uint64_t *tables, uint64_t pa, uint64_t arena) {
    if (pinned || !h.stopped()) return false;
    auto rd = [&](uint32_t o) { return h.smmuRead(o); };
    auto wr = [&](uint32_t o, uint32_t value) { h.smmuWrite(o, value); };
    plan = s1::plan(&sm8750hw::kUsbStream, 1, sm8750hw::kSmmuBytes, rd);
    if (plan.error || plan.matchCount != 1) return false;
    const uint64_t limit = 1ull << s1::paBitsFor(plan.pasize);
    if (!arena || arena > limit - Layout::kBytes || pa > limit - kUsbWindow.tableBytes() ||
        (arena < pa + kUsbWindow.tableBytes() && pa < arena + Layout::kBytes) ||
        !s1::initPageTables(kUsbWindow, tables, pa, plan.pasize)) return false;
    for (uint32_t offset = 0; offset < Layout::kBytes; offset += s1::kPage) {
      if (!s1::mapPage(kUsbWindow, tables, offset / s1::kPage, arena + offset, plan.pasize) ||
          s1::walk(kUsbWindow, tables, pa, kUsbWindow.iovaBase + offset) != arena + offset) return false;
    }
    if (s1::walk(kUsbWindow, tables, pa, kUsbWindow.iovaBase + Layout::kBytes)) return false;
    h.barrier();
    if (!h.stopped()) return false;
    // Same 100 ms TLB sync budget as Sm8750Sensors::applySmmu.
    const uint64_t until = h.nowUs() + 100000;
    bool clean = false;
    if (s1::apply(plan, pa, kUsbWindow.tableBytes(), rd, wr, [&] { return h.nowUs() >= until; }, &clean)) {
      pinned = !clean;
      return false;
    }
    tablePa = pa;
    pinned = active = true;
    return owns(rd);
  }

  template <class Hal>
  bool detach(Hal &h) {
    if (!pinned) return true;
    auto rd = [&](uint32_t o) { return h.smmuRead(o); };
    auto wr = [&](uint32_t o, uint32_t value) { h.smmuWrite(o, value); };
    if (!h.stopped() || !owns(rd)) return false;
    // Another client may have claimed the previously idle bank since
    // attach. Do not restore a route to it or disable a shared context.
    const auto &m = plan.matches[0];
    const unsigned old = m.oldS2cr & 255u;
    const bool restore = (m.oldSmr >> 31) && !(m.oldS2cr & 0x30000u) && old < plan.banks;
    if (restore && (rd((plan.pages + old) * s1::kPage + s1::kCbSctlr) & s1::kSctlrM)) return false;
    for (unsigned i = 0; i < plan.groups; ++i) {
      if (i == m.slot || !(rd(s1::smrOffset(i)) >> 31)) continue;
      const unsigned target = rd(s1::s2crOffset(i)) & 0x300ffu;
      if (target == plan.bank || (restore && target == old)) return false;
    }
    const uint64_t until = h.nowUs() + 100000;
    active = false;
    pinned = !s1::teardown(plan, rd, wr, [&] { return h.nowUs() >= until; });
    return !pinned;
  }
};
} // namespace sm8750usb::alor
