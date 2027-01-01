// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "spi.h"
#include <cstdio>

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
