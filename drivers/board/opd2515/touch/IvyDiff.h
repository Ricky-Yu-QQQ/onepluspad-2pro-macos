// SPDX-License-Identifier: BSD-2-Clause-Patent
// The GT9966 diagnostic interval in OPPO SM8845 ffca9066 goodix_brl_core.c:
// 441-485,2568-2636,2820-2827,4139-4158,4425-4448. This is not an HBP packet.
#pragma once
#include "IvyController.h"

namespace ivy::gt9966 {

// Completed register transactions from a serialized trace. The caller supplies a
// single uninterrupted DIFF interval (no reset, mode change or previous sample).
struct Transfer {
    uint32_t address;
    const uint8_t *data;
    size_t bytes;

    bool at(uint32_t reg, unsigned size) const
    {
        return address == reg && data && bytes == size;
    }
};

class Mutual {
    friend struct Differential;
    const uint8_t *bytes = nullptr;
    explicit Mutual(const uint8_t *p) : bytes(p) {}

public:
    Mutual() = default;
    explicit operator bool() const { return bytes != nullptr; }

    // Signed 16-bit TX-major samples. Preserve the full negative range.
    int signal(unsigned tx, unsigned rx) const
    {
        if (!bytes || tx >= txCount || rx >= rxCount) return 0;
        return int16_t(le16(bytes + 2 * (tx * rxCount + rx)));
    }
};

struct Differential {
    Transfer select, ack, ready, mutual, self, clear;

    // Borrowed view. Valid only while this capture remains unchanged.
    // The fixed AlgoLib registers apply when the frame base is 0x1036c.
    // Other firmware uses different registers even on the same chip.
    Mutual samples(const Controller &chip) const
    {
        if (!chip.command || chip.frame != frameAddress) return {};
        // goodix_brl_core.h:570-584. The 5 bytes beginning at length include
        // the checksum. The unused tail of the 16-byte transfer is unspecified.
        if (!select.at(chip.command, 16) || !ack.at(chip.command, 16)) return {};
        const uint8_t *cmd = select.data;
        if (cmd[0] || cmd[1] || cmd[2] != 5 || cmd[3] != 0x90 || cmd[4] != 0x82 ||
            !validSum(cmd + 2, 5) || ack.data[1] != 0x80) return {};
        constexpr uint32_t base = 0x10426, length = txCount * rxCount * 2;
        if (!ready.at(frameAddress, 1) || *ready.data != 0x80 ||
            !mutual.at(base, length) || !self.at(base + length + 16, (txCount + rxCount) * 2) ||
            !clear.at(frameAddress, 1) || *clear.data) return {};
        return Mutual(mutual.data);
    }
};

} // namespace ivy::gt9966
