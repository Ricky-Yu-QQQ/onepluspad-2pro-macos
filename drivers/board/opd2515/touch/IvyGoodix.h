// SPDX-License-Identifier: BSD-2-Clause-Patent
// Goodix GT9966, for a caller that already owns a serialized Mode 0 bus with CS high and CLK low.
// References are OPPO SM8845 ffca9066, tp/hbp/hbp/chips/goodix/gt99x6/gt99x6_core.c
// and touchpanel/oplus_touchscreen_v2/Goodix/GT9966/goodix_brl_core.{c,h} under vendor/oplus/kernel.
#pragma once
#include "IvyController.h"
#include <TouchSpiTiming.h>

namespace ivy::gt9966 {

enum class Format : uint8_t { Unknown, Legacy, Current };
enum class Event : uint8_t { Invalid, Data, ResetHint, Uplink };

struct Frame {
    Format format;
    Event event;
    uint16_t bytes;
};

// gt99x6_core.c:29–37,517–538. The transfer is 9+n bytes but the copy starts at byte 8.
// The final clocked byte is discarded. Use the 4 KiB target page for the transport bound.
constexpr unsigned maxBytes = 4096 - 9;

// gt99x6_core.c:181–233. A known format is fixed for the session, even on a reset hint.
inline Frame header(const uint8_t (&h)[16], Format format, size_t capacity)
{
    if (h[0] != 0x80) return {};
    if (format == Format::Unknown) format = validSum(h, 14) ? Format::Legacy : Format::Current;
    if (format != Format::Legacy && format != Format::Current) return {};
    const bool legacy = format == Format::Legacy;
    const unsigned bytes = legacy ? 14 : 16;
    const uint16_t n = le16(h + (legacy ? 6 : 3));
    if (!validSum(h, bytes) || n < bytes || n > maxBytes || n > capacity) return {};
    Event event = Event::Data;
    if (legacy && (h[9] & 0x10)) event = Event::Uplink;
    else if (legacy ? (h[9] & 0x80) : (h[7] & 1)) event = Event::ResetHint;
    return {format, event, n};
}

struct Stream {
    Format format = Format::Unknown;

    // Read the fixed Ivy IC-info window, without deriving any SPI address from its contents.
    static Controller inspect(touch_spi *bus, uint8_t (&info)[infoBytes])
    {
        if (!bus || !normalImage(bus)) return {};
        readRegister(bus, 0x10070, info, infoBytes);
        return Controller::decode(info, infoBytes);
    }

    // gt99x6_core.c:62,123–133,247–265,589–609. Only normal PID 9966 (goodix_brl_core.h:36–37)
    // is in scope. A gesture image and a stuck-low bus must not be treated as normal input.
    // Scratch is usable only for the returned length. This never interprets raw frames as contacts.
    Frame capture(touch_spi *bus, uint8_t *scratch, size_t capacity)
    {
        if (!bus || !scratch || capacity < 14 || !normalImage(bus)) return {};
        uint8_t first[16];
        readRegister(bus, frameAddress, first, sizeof(first));
        const Frame frame = header(first, format, capacity);
        if (!frame.bytes) return {};
        readRegister(bus, frameAddress, scratch, frame.bytes);
        // CS was released between reads. This comparison covers the overlapping bytes only.
        for (unsigned i = 0; i < sizeof(first) && i < frame.bytes; ++i)
            if (first[i] != scratch[i]) return {};
        format = frame.format;
        return frame;
    }

private:
    static bool normalImage(touch_spi *bus)
    {
        uint8_t version[28];
        readRegister(bus, 0x10014, version, sizeof(version));
        return validSum(version, sizeof(version)) && version[10] == '9' && version[11] == '9' &&
               version[12] == '6' && version[13] == '6';
    }

    static void readRegister(touch_spi *bus, uint32_t address, uint8_t *out, size_t count)
    {
        const uint8_t command[] = {0xf1, uint8_t(address >> 24), uint8_t(address >> 16),
                                   uint8_t(address >> 8), uint8_t(address), 0xff, 0xff, 0xff};
        int high = 0;
        touch_spi_set(bus, TOUCH_SPI_MOSI, 0);
        touch_spi_begin(bus);
        for (uint8_t byte : command) touch_spi_write_byte(bus, byte, &high, 0);
        touch_spi_set(bus, TOUCH_SPI_MOSI, 0);
        touch_spi_pace(bus);
        for (size_t i = 0; i < count; ++i) out[i] = touch_spi_read_byte(bus);
        (void)touch_spi_read_byte(bus);
        touch_spi_end(bus);
    }
};

} // namespace ivy::gt9966
