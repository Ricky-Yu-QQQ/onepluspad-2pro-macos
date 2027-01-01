// SPDX-License-Identifier: BSD-2-Clause-Patent
// GT9966 on the Ivy board. OPPO SM8845 ffca9066, GT9966/goodix_brl_core.{c,h}
// and goodix/goodix_ts_berlin 6c4b8158, goodix_ts_core.h and goodix_brl_hw.c.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace ivy::gt9966 {

inline uint16_t le16(const uint8_t *p)
{
    return uint16_t(p[0] | uint32_t(p[1]) << 8);
}

inline uint32_t le32(const uint8_t *p)
{
    return le16(p) | (uint32_t(le16(p + 2)) << 16);
}

// OPPO goodix_brl_core.c:387-403. Version, IC information, commands and frame headers.
inline bool validSum(const uint8_t *p, unsigned bytes)
{
    if (bytes < 2) return false;
    unsigned sum = 0;
    for (unsigned i = 0; i < bytes - 2; ++i) sum += p[i];
    return uint16_t(sum) == le16(p + bytes - 2);
}

// Ivy vnd_algo_config_main.xml:10-28 and gdix_get_ic_info in the normal Ivy AFE.
constexpr unsigned txCount = 32, rxCount = 48, infoBytes = 512;
constexpr uint32_t frameAddress = 0x1036c;

struct Controller {
    uint32_t command;
    uint32_t frame;
    uint16_t headerBytes;

    // Input may have padding after the length. Do not interpret bytes outside it.
    static Controller decode(const uint8_t *p, size_t size)
    {
        if (!p || size < 4) return {};
        const unsigned length = le16(p);
        if (length < 12 + 2 || length > infoBytes || length > size || !validSum(p, length)) return {};
        const unsigned end = length - 2;
        const uint8_t *geometry = nullptr, *registers = nullptr, *protocol = nullptr;
        unsigned touchOffset;
        if (p[3] == 2) {
            // Goodix goodix_ts_core.h:290-360,416-421. One length byte (includes
            // this header), 12 version bits and 12 tag bits. Packages may be reordered.
            for (unsigned i = 12; i < end;) {
                const unsigned bytes = p[i];
                if (bytes < 4 || bytes > end - i) return {};
                const uint8_t *data = p + i + 4;
                switch (le32(p + i) >> 20) {
                case 20:
                    if (geometry || bytes < 8) return {};
                    geometry = data;
                    break;
                case 120:
                    if (registers || bytes < 28) return {};
                    registers = data;
                    break;
                case 160:
                    if (protocol || bytes < 24) return {};
                    protocol = data;
                    break;
                }
                i += bytes;
            }
            if (!geometry || !registers || !protocol) return {};
            touchOffset = 7; // frame address, header length, support byte
        } else {
            // OPPO goodix_brl_core.h:460-556, .c:1088-1167. The five counts
            // describe actual table lengths. Accept the local driver's capacities.
            if (p[3] > 1 || end < 32) return {};
            geometry = p + 28;
            unsigned i = 32;
            constexpr unsigned limits[] = {5, 5, 5, 5, 8};
            for (unsigned limit : limits) {
                if (i == end || p[i] > limit) return {};
                unsigned bytes = 1 + 2 * p[i];
                if (bytes > end - i) return {};
                i += bytes;
            }
            if (end - i < 114) return {};
            registers = p + i;
            protocol = registers + 24;
            touchOffset = 20;
        }
        // Goodix goodix_brl_hw.c:1111-1116 and OPPO goodix_brl_core.c:1320-1326.
        if (geometry[0] != txCount || geometry[1] != rxCount ||
            !le32(registers) || !le32(registers + 18) || !le32(protocol + touchOffset)) return {};
        return {le32(registers), le32(protocol), le16(protocol + 4)};
    }
};

} // namespace ivy::gt9966
