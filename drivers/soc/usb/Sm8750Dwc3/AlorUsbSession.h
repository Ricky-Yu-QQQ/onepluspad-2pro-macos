// SPDX-License-Identifier: BSD-2-Clause-Patent
// The inherited device path of Sm8750Dwc3 only. Full-size USB2 event ring
// polled with its IRQ masked during the timed, storage-free Mini diagnostic.
#pragma once
#include "AlorUsbSurvey.h"
#include "AlorUsbLog.h"
#include "AlorUsbWindow.h"

namespace sm8750usb::alor {

// No changes to the charger, clocks, external PHY, QSCRATCH or port role.
// Inside DWC3, Gadget keeps SUSPHY and ENBLSLPM clear across commands
// (OPPO common b5053c3 gadget.c:319-343,2612-2635; alor-usb.dtsi:79-85).
template <class Io>
struct Core : Io {
  uint32_t id = 0;
  bool failed = false;

  bool accessible() {
    using namespace dwc3;
    if (failed) return false;
    Survey s{};
    auto read = [&](uint64_t addr, uint32_t &v) {
      if (addr == sm8750hw::kDwc3 + GSNPSID && !(s.ref2 & 1)) return false;
      return this->readSurvey(addr, v);
    };
    if (s.sample(read) != Survey::Configured || (id && id != s.id) ||
        roleOf(s.gctl) != ROLE_DEVICE || (s.gctl & GCTL_CORESOFTRESET) ||
        (rd(GSTS) & GSTS_CURMOD_MASK) != GSTS_CURMOD_DEVICE ||
        (rd(GUSB2PHYCFG) | rd(GUSB3PIPECTL)) >> 31) {
      failed = true;
      return false;
    }
    id = s.id;
    return true;
  }

  uint32_t rd(uint32_t off) {
    if (failed) return ~0u;
    uint32_t v = this->coreRead(off);
    if (v == ~0u) failed = true;  // in particular, all ones would look like DEVCTRLHLT
    return v;
  }
  void wr(uint32_t off, uint32_t v) {
    if (!failed) this->coreWrite(off, v);
  }
  void udelay(unsigned us) {
    if (!failed) {
      this->delay(us);
      accessible();  // clock/role loss while waiting, including HALT and CSFTRST
    }
  }
  bool stopped() {
    using namespace dwc3;
    return accessible() && !(rd(DCTL) & (DCTL_RUN_STOP | DCTL_CSFTRST)) &&
           (rd(DSTS) & DSTS_DEVCTRLHLT) && !failed;
  }
  bool inherited() {
    using namespace dwc3;
    if (!accessible()) return false;
    // OPPO common core.h:932-937. EP0, notify IN, bulk IN/OUT (logical 2).
    const uint32_t hw = rd(GHWPARAMS3), in = (hw >> 18) & 31, total = (hw >> 12) & 63;
    const uint32_t lo = rd(GEVNTADRLO), hi = rd(GEVNTADRHI), events = rd(DEVTEN);
    return in >= 3 && total >= in + 3 && (lo || hi || events) &&
           !(rd(DCTL) & DCTL_CSFTRST) && rd(DSTS) != ~0u && !failed;
  }
  uint64_t dmaPhys() { return kUsbWindow.iovaBase; }
};

template <class Io>
struct Session {
  using Port = LogPort<Core<Io>>;
  Port h{};
  Gadget<Port> gadget{};
  UsbWindow window{};

  bool owns() {
    return window.owns([&](uint32_t o) { return h.smmuRead(o); });
  }
  bool ready() {
    return owns() && !(h.smmuRead(window.plan.cb + s1::kCbFsr) & s1::kFsrFaults);
  }

  bool begin(uint64_t *tables, uint64_t tablePa, uint64_t arenaPa) {
    if (!h.inherited()) return false;
    {
      // Don't disconnect working firmware if another active domain owns USB.
      typename Io::Guard guard(0x55534231u);
      if (!guard.held || s1::plan(&sm8750hw::kUsbStream, 1, sm8750hw::kSmmuBytes,
                                  [&](uint32_t o) { return h.smmuRead(o); }).error) return false;
    }
    gadget.bind(&h, 1, kProduct);
    uint32_t waited = 0;
    if (!h.inherited() || !gadget.halt(100) || !h.stopped() ||
        !gadget.softReset((h.id >> 16) != 0x5533, &waited) || !h.stopped()) return false;
    {
      typename Io::Guard guard(0x55534231u);
      if (!guard.held || !window.attach(h, tables, tablePa, arenaPa)) return false;
    }
    return h.stopped() && ready() && gadget.init() && h.stopped() && ready() &&
           ownsRing() && gadget.run(50) && !h.failed;
  }

  // A different event address or mask can mean another owner, even
  // while the same SID still points at our memory. Latch the loss.
  bool ownsRing() {
    using namespace dwc3;
    if (h.rd(GEVNTADRLO) != h.dmaPhys() || h.rd(GEVNTADRHI) ||
        h.rd(GEVNTSIZ) != (GEVNTSIZ_INTMASK | Layout::kEventBytes)) h.failed = true;
    return !h.failed;
  }

  bool service() {
    using namespace dwc3;
    if (!h.accessible() || !ready() || (h.rd(DCTL) & (DCTL_RUN_STOP | DCTL_CSFTRST)) != DCTL_RUN_STOP ||
        (h.rd(DSTS) & DSTS_DEVCTRLHLT) || !ownsRing()) return false;
    gadget.poll();
    if (h.failed || gadget.wedged() || gadget.stats.erratic || gadget.stats.overflows) return false;
    h.service(gadget);
    return !h.failed && !gadget.wedged();
  }

  // No cold fallback or retry. If we cannot prove ownership and a clean
  // halt, retain the allocations for the rest of this RAM boot.
  bool end() {
    if (!window.pinned) return true;
    if (!owns() || !h.accessible() || !ownsRing() || (h.rd(dwc3::DCTL) & dwc3::DCTL_CSFTRST) ||
        !gadget.halt(100) || !h.stopped()) return false;
    typename Io::Guard guard(0x55534231u);
    return guard.held && h.stopped() && ownsRing() && window.detach(h);
  }
};
} // namespace sm8750usb::alor
