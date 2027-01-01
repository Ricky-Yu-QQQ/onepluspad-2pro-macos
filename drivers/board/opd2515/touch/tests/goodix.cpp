// SPDX-License-Identifier: BSD-2-Clause-Patent
// Drive MISO from edges and observe MOSI at physical clock positions, independently of the read API.
#include "IvyGoodix.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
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

static Bytes version(const char *id = "9966")
{
    Bytes b(28);
    std::copy_n(id, 4, b.begin() + 10);
    seal(b, 28);
    return b;
}

static Bytes probe(bool old, unsigned n, uint8_t flags = 0)
{
    Bytes h(16);
    h[0] = 0x80;
    h[1] = 0x11;
    h[2] = 0x22;
    h[old ? 9 : 7] = flags;
    h[old ? 6 : 3] = uint8_t(n);
    h[old ? 7 : 4] = uint8_t(n >> 8);
    seal(h, old ? 14 : 16);
    return h;
}

static void run(Stream &stream, const Bytes &v, const Bytes &h, const Bytes &data,
                unsigned capacity, Event event, Format expected)
{
    touch_spi s;
    s.reply(0x10014, v);
    if (!h.empty()) s.reply(0x1036c, h);
    if (!data.empty()) s.reply(0x1036c, data);
    Bytes scratch(capacity + 2, 0x7d);
    auto result = stream.capture(&s, scratch.data() + 1, capacity);
    s.done();
    assert(result.event == event && stream.format == expected);
    assert(scratch.front() == 0x7d && scratch.back() == 0x7d);
    if (event == Event::Invalid) assert(result.bytes == 0 && result.format == Format::Unknown);
    else {
        assert(result.format == expected && result.bytes == data.size());
        assert(std::equal(data.begin(), data.end(), scratch.begin() + 1));
    }
}

int main()
{
    constexpr auto invalid = Event::Invalid;
    constexpr auto unknown = Format::Unknown;
    Stream s;
    touch_spi idle;
    uint8_t tiny[13];
    assert(!s.capture(nullptr, tiny, sizeof(tiny)).bytes);
    assert(!s.capture(&idle, nullptr, 16).bytes);
    assert(!s.capture(&idle, tiny, sizeof(tiny)).bytes);
    idle.done();
    const auto v = version();
    uint8_t info[infoBytes];
    assert(!Stream::inspect(nullptr, info).command);
    touch_spi survey;
    survey.reply(0x10014, version("GEST"));
    assert(!Stream::inspect(&survey, info).command);
    survey.done();
    Bytes legacy(512);
    legacy[0] = 153;
    legacy[28] = 32;
    legacy[29] = 48;
    // Empty frequency tables, misc at 37. The unused IC window can contain unrelated data.
    legacy[37] = 0x80;
    legacy[38] = 2;
    legacy[39] = legacy[57] = legacy[83] = 1;
    legacy[61] = 0x6c;
    legacy[62] = 3;
    legacy[63] = 1;
    legacy[65] = 14;
    legacy.back() = 0x8f;
    seal(legacy, 153);
    for (int pass : {1, 0}) {
        touch_spi check;
        check.reply(0x10014, v);
        if (!pass) legacy[152] ^= 1;
        check.reply(0x10070, legacy);
        const Controller map = Stream::inspect(&check, info);
        check.done();
        assert(check.clocks == (37 + 521) * 8);
        assert(std::equal(legacy.begin(), legacy.end(), info));
        assert(map.command == (pass ? 0x10280u : 0u));
        assert(map.frame == (pass ? 0x1036cu : 0u));
        assert(map.headerBytes == (pass ? 14u : 0u));
    }
    auto broken = v;
    broken.back() ^= 1;
    for (const Bytes &bad : {broken, version("GEST"), version("9916"), Bytes(28), Bytes(28, 0xff)})
        run(s, bad, {}, {}, 16, invalid, unknown);

    for (unsigned i = 10; i < 14; ++i) {
        auto wrong = v;
        wrong[i] ^= 1;
        seal(wrong, 28);
        run(s, wrong, {}, {}, 16, invalid, unknown);
    }
    for (bool old : {true, false}) {
        const unsigned min = old ? 14 : 16;
        const Format format = old ? Format::Legacy : Format::Current;
        for (unsigned n = 0; n <= 65535; ++n) {
            const auto h = probe(old, n);
            uint8_t raw[16];
            std::copy_n(h.begin(), 16, raw);
            const auto result = header(raw, unknown, 65535);
            if (n >= min && n <= 4087) assert(result.bytes == n && result.format == format);
            else assert(result.event == invalid && !result.bytes);
        }

        for (unsigned n : {min, min + 1}) {
            // Exact capacity: even the first read past the caller's allocation must trip ASan.
            touch_spi exact;
            auto prefix = probe(old, n);
            exact.reply(0x10014, v);
            exact.reply(0x1036c, prefix);
            prefix.resize(n, 0x38);
            exact.reply(0x1036c, prefix);
            Bytes bytes(n);
            Stream transaction;
            assert(transaction.capture(&exact, bytes.data(), n).bytes == n);
            assert(bytes == prefix);
            exact.done();
        }

        Stream stream;
        for (unsigned n : {0u, min - 1, 4088u, 65535u})
            run(stream, v, probe(old, n), {}, 65535, invalid, unknown);
        auto h = probe(old, 18);
        h[1] ^= 1;
        run(stream, v, h, {}, 18, invalid, unknown);
        h[0] ^= 1;
        seal(h, min);
        run(stream, v, h, {}, 18, invalid, unknown);

        h = probe(old, 18);
        auto data = h;
        data.resize(18);
        data[1]--;
        data[2]++;
        run(stream, v, h, data, 18, invalid, unknown);
        for (unsigned n : {min, min + 1, 16u, 255u, 256u, 4087u}) {
            h = probe(old, n);
            data = h;
            data.resize(n, 0x5a);
            run(stream, v, h, data, n, Event::Data, format);
            run(stream, v, h, data, n + 1, Event::Data, format);
            if (n > 14) run(stream, v, h, {}, n - 1, invalid, format);
        }
        h = probe(old, 16, old ? 0x80 : 1);
        run(stream, v, h, h, 16, Event::ResetHint, format);
        run(stream, v, probe(!old, 16), {}, 16, invalid, format);
        if (old) {
            h = probe(true, 16, 0x90);
            run(stream, v, h, h, 16, Event::Uplink, format);
            h = probe(true, 16);
            data = h;
            data[15] ^= 0x31;
            run(stream, v, h, data, 16, invalid, format);
        }
        run(stream, broken, {}, {}, 18, invalid, format);
        h = probe(old, 16);
        run(stream, v, h, h, 16, Event::Data, format);
    }

    auto both = probe(true, 16);
    seal(both, 16);
    run(s, v, both, both, 16, Event::Data, Format::Legacy);
    std::puts("GT9966: 131072 length cases and Mode 0 transactions passed");
}
