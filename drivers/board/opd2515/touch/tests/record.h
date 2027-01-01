// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic successful bus transcript, independent of the normal HBP stream.
#pragma once
#include "IvyDiff.h"

namespace trace {

struct Scan {
    uint8_t command[16] = {0, 0, 5, 0x90, 0x82, 0x17, 1, 0xae};
    uint8_t ack[16] = {0x32, 0x80}, ready = 0x80, clear = 0;
    uint8_t mutual[3072]{}, self[160]{};

    void put(unsigned tx, unsigned rx, int value)
    {
        unsigned n = (tx * 48 + rx) * 2;
        mutual[n] = uint8_t(value);
        mutual[n + 1] = uint8_t(uint16_t(value) >> 8);
    }

    ivy::gt9966::Differential records() const
    {
        return {{0x10280, command, 16}, {0x10280, ack, 16}, {0x1036c, &ready, 1},
                {0x10426, mutual, 3072}, {0x11036, self, 160}, {0x1036c, &clear, 1}};
    }
};

} // namespace trace
