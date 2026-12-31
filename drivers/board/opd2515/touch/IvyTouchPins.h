// SPDX-License-Identifier: BSD-2-Clause-Patent
// pinctrl-alor.c PINGROUP. Snapshot only. Mux selection alone cannot establish ownership.
#pragma once
#include <Sm8750TlmmIrq.h>

namespace ivy {

enum PinIndex { Miso, Mosi, Clk, Cs, Irq, Reset, Count };

struct Sample {
    uint32_t control, io, interrupt;

    unsigned function() const { return (control >> 2) & 15; }
    bool egpioAway() const { return (control & (1u << 11)) && !(control & (1u << 12)); }
    bool outputHigh() const { return !function() && !egpioAway() && (control & (1u << 9)) && (io & 2); }
};

template<class Pin>
bool snapshot(const unsigned (&pins)[Count], const sm8750tlmm::ReservedRanges &extra, Sample (&data)[Count])
{
    // Pin::open already reads the page. Check the entire set first.
    for (unsigned i = 0; i < Count; ++i) {
        if (pins[i] >= sm8750irq::tlmm::kGpios || extra.excludes(pins[i])) return false;
        for (unsigned j = 0; j < i; ++j)
            if (pins[j] == pins[i]) return false;
    }
    for (unsigned i = 0; i < Count; ++i) {
        Pin pin{};
        if (!pin.open(pins[i], true)) return false;
        const Sample sample{pin.control, pin.regs[1], pin.intr};
        pin.map->release();
        if (sample.control == ~0u || sample.io == ~0u || sample.interrupt == ~0u) return false;
        data[i] = sample;
    }
    return true;
}

}  // namespace ivy
