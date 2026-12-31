// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <cassert>
#include <initializer_list>
#include "IvyTouchBoard.h"
#include "IvyTouchPins.h"

using namespace ivy;
static_assert(pins[Miso] == 48 && pins[Mosi] == 49 && pins[Clk] == 50 && pins[Cs] == 51);
static_assert(pins[Irq] == 55 && pins[Reset] == 161);
static unsigned opened, closed, failAt = Count, unreadable = Count;
struct Fake {
    uint32_t control, regs[2], intr;
    Fake *map;
    bool open(unsigned gpio, bool readOnly)
    {
        const unsigned i = opened++;
        assert(readOnly && i < Count && gpio == pins[i]);
        if (i == failAt) return false;
        map = this;
        control = i == Reset ? 0x2c0 : i == Irq ? 0xc3 : 0x44;
        if (i == Mosi) control |= 1u << 11;
        regs[1] = i == Reset ? 3 : 0;
        intr = i == unreadable ? ~0u : i == Irq ? 0x31b : 0;
        return true;
    }
    void release() { assert(map == this); map = nullptr; ++closed; }
};

int main()
{
    Sample samples[Count]{};
    auto ranges = sm8750tlmm::ReservedRanges::boardDefault();
    unsigned bad[Count] = {48, 49, 50, 51, 55, 46};
    assert(!snapshot<Fake>(bad, ranges, samples));
    bad[Reset] = 205;
    assert(!snapshot<Fake>(bad, ranges, samples));
    bad[Reset] = 50;
    assert(!snapshot<Fake>(bad, ranges, samples));
    auto extra = ranges;
    extra.ranges[extra.count++] = {161, 1};
    assert(!snapshot<Fake>(pins, extra, samples));
    assert(!opened && !closed);
    for (failAt = 0; failAt < Count; ++failAt) {
        opened = closed = 0;
        assert(!snapshot<Fake>(pins, ranges, samples));
        assert(opened == failAt + 1 && closed == failAt);
    }
    for (unreadable = 0; unreadable < Count; ++unreadable) {
        opened = closed = 0;
        assert(!snapshot<Fake>(pins, ranges, samples));
        assert(opened == unreadable + 1 && closed == opened);
    }
    opened = closed = 0;
    assert(snapshot<Fake>(pins, ranges, samples));
    assert(opened == Count && closed == Count);
    assert(samples[Miso].function() == 1 && !samples[Miso].egpioAway());
    assert(samples[Mosi].function() == 1 && samples[Mosi].egpioAway());
    assert(sm8750irq::tlmm::foreignEnabled(samples[Irq].interrupt));
    assert(!samples[Irq].outputHigh() && samples[Reset].outputHigh());
    for (unsigned ctl : {0xc0u, 0x2c4u, 0xac0u}) {
        samples[Reset].control = ctl;
        assert(!samples[Reset].outputHigh());
    }
    samples[Reset].control = 0x2c0;
    samples[Reset].io = 0;
    assert(!samples[Reset].outputHigh());
}
