// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic GT9966 traces only. Nothing here is a recorded scan or a measured calibration.
#include "spi.h"
#include "replay.h"
#include "IvyLegacy.h"
#include <cstdio>

using Change = LegacyReplay::Change;
constexpr Controller chip{0x10280, 0x1036c, 14};

static void word(Bytes &b, size_t i, unsigned v)
{
    b.at(i) = uint8_t(v);
    b.at(i + 1) = uint8_t(v >> 8);
}

static Bytes packet(unsigned seq, bool self)
{
    Bytes b(self ? 3260 : 3094);
    b[0] = 0x80;
    b[1] = 1;
    b[2] = self ? 3 : 1;
    word(b, 4, seq);
    word(b, 6, unsigned(b.size()));
    seal(b, 14);
    word(b, 14, 0x5221);
    for (unsigned i = 0; i < 1536; ++i) word(b, 20 + 2 * i, 33000 + i);
    if (self) std::fill(b.begin() + 3092, b.end() - 2, 0xc1);
    word(b, b.size() - 2, seq);
    return b;
}

struct Trace : Screen {
    explicit Trace(Change sign = Change::Rising) : replay(sign) {}
    Stream stream;
    LegacyReplay replay;
    uint8_t scratch[maxBytes]{};

    bool feed(const Bytes &b, bool quiet = false, const Bytes *first = nullptr)
    {
        touch_spi bus;
        bus.reply(0x10014, version());
        const auto &probe = first ? *first : b;
        bus.reply(0x1036c, Bytes(probe.begin(), probe.begin() + 16));
        bus.reply(0x1036c, b);
        const Frame f = stream.capture(&bus, scratch, sizeof(scratch));
        bus.done();
        assert(f.event == (first ? Event::Invalid : Event::Data));
        return replay.replay(chip, f, scratch, b.size(), quiet, *this);
    }

    bool sample(const Bytes &b, bool quiet = false)
    {
        const Frame f{Format::Legacy, Event::Data, uint16_t(b.size())};
        return replay.replay(chip, f, b.data(), b.size(), quiet, *this);
    }
};

static void compare(bool self, Change sign)
{
    Trace test(sign);
    Replay oracle;
    // An anchor, two fingers, motion, one lift, last lift, silent. Wrap between down and motion.
    for (unsigned n = 0; n < 6; ++n) {
        Bytes b = packet(65534 + n, self);
        oracle.scan = {};
        auto point = [&](unsigned x, unsigned y, int z) {
            oracle.scan.put(x, y, z);
            const unsigned i = 48 * x + y;
            int change = sign == Change::Rising ? z : -z;
            word(b, 20 + 2 * i, unsigned(33000 + int(i) + change));
        };
        if (n == 1 || n == 2) point(0, 0, 310);
        if (n >= 1 && n <= 3) {
            point(31, 47, 280);
            point(30, 47, n == 2 ? 320 : 80);
        }
        if (self) b[3098 + n] ^= 0xdd; // self readings are independent of mutual
        assert(test.feed(b, !n) == oracle.step());
        assert(test.replay.anchored() && !test.router.blocked);
        assert(test.out.count == oracle.out.count && test.out.noteCount == oracle.out.noteCount);
        for (unsigned r = 0; r < oracle.out.count; ++r)
            assert(std::equal(test.out.report[r], test.out.report[r] + 49, oracle.out.report[r]));
    }
    assert(test.router.downs == 2 && test.router.ups == 2);
}

static void transport()
{
    for (unsigned fault = 0; fault < 4; ++fault) {
        Trace t;
        assert(!t.feed(packet(5, false), true));
        auto down = packet(6, false);
        word(down, 20, 34000);
        assert(t.feed(down) && t.router.downs == 1);
        auto next = packet(7, false);
        if (!fault) {
            auto other = packet(8, false);
            assert(t.feed(next, false, &other));
            assert(std::equal(next.begin(), next.end(), t.scratch));
        } else if (fault == 1) {
            touch_spi bus;
            bus.reply(0x10014, version("GEST"));
            std::copy(next.begin(), next.end(), t.scratch);
            auto bad = t.stream.capture(&bus, t.scratch, maxBytes);
            bus.done();
            assert(!bad.bytes && t.replay.replay(chip, bad, t.scratch, next.size(), false, t));
        } else if (fault == 2) {
            assert(t.feed(next, true)); // not a silent reset
        } else {
            next.back() ^= 1;
            assert(t.feed(next));
        }
        assert(!t.replay.anchored());
        t.cancelled(1);
        assert(!t.feed(packet(8, false)) && !t.replay.anchored() && t.router.blocked);
        assert(!t.feed(packet(9, false), true) && t.replay.anchored() && !t.router.blocked);
        down = packet(10, false);
        word(down, 20, 34500);
        assert(t.feed(down) && t.router.downs == 2);
    }
}

static void validation()
{
    Trace t;
    Bytes b = packet(90, true);
    auto p = b.data();
    const Frame ok{Format::Legacy, Event::Data, 3260};
    auto rejects = [&](Controller info, Frame f, const uint8_t *a, size_t n) {
        assert(!t.replay.replay(info, f, a, n, true, t));
        assert(!t.replay.anchored() && t.router.blocked);
    };
    rejects(chip, ok, nullptr, 3260);
    rejects({0, 0x1036c, 14}, ok, p, 3260);
    rejects({1, 0x1036d, 14}, ok, p, 3260);
    rejects({1, 0x1036c, 16}, ok, p, 3260);
    rejects(chip, {Format::Current, Event::Data, 3260}, p, 3260);
    rejects(chip, {Format::Legacy, Event::ResetHint, 3260}, p, 3260);
    rejects(chip, {Format::Legacy, Event::Data, 3094}, p, 3260);
    for (unsigned n = 0; n <= 3261; ++n) {
        if (n == 3260) continue;
        Bytes shortRead = b;
        shortRead.resize(n);
        shortRead.shrink_to_fit();
        rejects(chip, {Format::Legacy, Event::Data, uint16_t(n)}, shortRead.data(), n);
    }
    for (unsigned i : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 3258, 3259}) {
        auto changed = b;
        changed[i] ^= 1;
        if (i < 12) seal(changed, 14);
        rejects(chip, ok, changed.data(), 3260);
    }
    auto bad = b;
    word(bad, 6, 3258); // valid, shorter header but the capture reported 3260
    seal(bad, 14);
    rejects(chip, ok, bad.data(), 3260);
    bad = b;
    seal(bad, 16);
    rejects(chip, ok, bad.data(), 3260);
    bad = b;
    std::fill(bad.begin() + 20, bad.begin() + 30, 0);
    rejects(chip, ok, bad.data(), 3260);
    std::fill(bad.begin() + 20, bad.begin() + 3092, 0xff);
    rejects(chip, ok, bad.data(), 3260);
    for (unsigned i : {14, 15, 16, 17, 18, 19, 3092, 3093, 3094, 3095, 3096, 3097}) {
        assert(!t.sample(b, true) && t.replay.anchored());
        auto next = packet(91, true);
        next[i] ^= 1;
        assert(!t.sample(next) && !t.replay.anchored());
    }
    for (const auto &n : {packet(90, true), packet(89, true), packet(92, true), packet(91, false)}) {
        assert(!t.sample(b, true) && t.replay.anchored());
        assert(!t.sample(n) && !t.replay.anchored());
    }
}

static void range()
{
    for (auto change : {Change::Falling, Change::Rising}) {
        for (int value : {-32769, -32768, 32767, 32768}) {
            Trace t(change);
            auto start = packet(100, false), data = packet(101, false);
            int raw = change == Change::Rising ? value : -value;
            int base = raw < 0 ? 35000 : 1000;
            word(start, 3090, unsigned(base));
            word(data, 3090, unsigned(base + raw));
            t.sample(start, true);
            assert(t.replay.anchored());
            t.sample(data);
            assert(t.replay.anchored() == (value >= -32768 && value <= 32767));
            assert(t.router.downs == (value == 32767));
        }
    }
    Trace t;
    assert(!t.sample(packet(10, false), true));
    auto palm = packet(11, false);
    for (unsigned i = 0; i < 150; ++i) word(palm, 20 + 2 * i, 37000);
    assert(!t.sample(palm) && t.router.blocked && t.replay.anchored());
    assert(!t.sample(packet(12, false)) && !t.router.blocked && t.replay.anchored());
}

int main()
{
    for (bool self : {false, true})
        for (Change sign : {Change::Rising, Change::Falling}) compare(self, sign);
    transport();
    validation();
    range();
    std::puts("GT9966 synthetic legacy SPI to HID, continuity and rearm passed");
}
