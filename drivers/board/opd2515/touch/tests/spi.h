// SPDX-License-Identifier: BSD-2-Clause-Patent
// Drive MISO from edges and observe MOSI at physical clock positions, independently of the read API.
#pragma once
#include "IvyGoodix.h"
#include <algorithm>
#include <cassert>
#include <vector>

using namespace ivy::gt9966;
using Bytes = std::vector<uint8_t>;

struct touch_spi {
    struct Reply { Bytes tx, rx; };
    std::vector<Reply> replies;
    unsigned next = 0, clocks = 0, now = 0;
    int level[4] = {0, 1, 0, 1};
    bool paced = false;

    void reply(uint32_t address, Bytes bytes)
    {
        assert((address >> 16) == 1);
        // Android gt99x6_core.c:522–538. Sample zero begins on the 65th rising edge.
        Bytes tx{0xf1, 0, 1, uint8_t(address >> 8), uint8_t(address), 0xff, 0xff, 0xff};
        Bytes rx{0xca, 0x20, 0, 1, 2, 3, 4, 0x73};
        rx.insert(rx.end(), bytes.begin(), bytes.end());
        rx.push_back(0xbc);
        tx.resize(9 + bytes.size());
        replies.push_back({tx, rx});
    }

    void done() const
    {
        assert(next == replies.size() && level[TOUCH_SPI_CS] && !level[TOUCH_SPI_CLK]);
        unsigned total = 0;
        for (const auto &r : replies) total += 8 * r.tx.size();
        assert(clocks == total);
    }
};

static inline void touch_spi_set(touch_spi *s, touch_spi_pin pin, int high)
{
    assert(pin != TOUCH_SPI_MISO && (high == 0 || high == 1));
    if (pin == TOUCH_SPI_CS) {
        assert(!s->level[TOUCH_SPI_CLK] && high != s->level[pin]);
        assert(s->next < s->replies.size());
        if (high) {
            assert(s->now == 8 * s->replies[s->next].tx.size());
            ++s->next;
        } else s->now = 0;
    } else if (pin == TOUCH_SPI_CLK) {
        assert(!s->level[TOUCH_SPI_CS] && high != s->level[pin] && s->paced);
        if (high) {
            const auto &r = s->replies[s->next];
            const unsigned byte = s->now / 8, bit = 7 - (s->now % 8);
            assert(byte < r.rx.size() && byte < r.tx.size());
            assert(s->level[TOUCH_SPI_MOSI] == ((r.tx[byte] >> bit) & 1));
            s->level[TOUCH_SPI_MISO] = (r.rx[byte] >> bit) & 1;
            ++s->now;
            ++s->clocks;
        }
    } else assert(!s->level[TOUCH_SPI_CLK]);
    s->level[pin] = high;
    s->paced = false;
}

static inline uint32_t touch_spi_get(touch_spi *s, touch_spi_pin pin)
{
    assert(pin == TOUCH_SPI_MISO && s->level[TOUCH_SPI_CLK]);
    return s->level[pin];
}

static inline void touch_spi_barrier(touch_spi *) {}
static inline void touch_delay_us(unsigned) {}
static inline void touch_spi_pace(touch_spi *s) { s->paced = true; }
static inline void touch_spi_pace_queued(touch_spi *) { assert(false); }
static inline void touch_spi_pace_loaded(touch_spi *s, uint32_t) { s->paced = true; }

static void seal(Bytes &b, unsigned n)
{
    unsigned sum = 0;
    for (unsigned i = 0; i + 2 < n; ++i) sum += b[i];
    b[n - 2] = uint8_t(sum);
    b[n - 1] = uint8_t(sum >> 8);
}

static inline Bytes version(const char *id = "9966")
{
    Bytes b(28);
    std::copy_n(id, 4, b.begin() + 10);
    seal(b, 28);
    return b;
}
