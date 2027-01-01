// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "record.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

using namespace ivy::gt9966;
using Bytes = std::vector<uint8_t>;

static void write(Bytes &b, unsigned offset, unsigned word)
{
    for (unsigned i = 0; i < 4; ++i) b.at(offset + i) = uint8_t(word >> (i * 8));
}

static void seal(Bytes &b)
{
    unsigned sum = 0;
    b[0] = uint8_t(b.size());
    b[1] = uint8_t(b.size() >> 8);
    for (size_t i = 0; i + 2 < b.size(); ++i) sum += b[i];
    b[b.size() - 2] = uint8_t(sum);
    b[b.size() - 1] = uint8_t(sum >> 8);
}

static Bytes legacy()
{
    Bytes b(32);
    b[3] = 1;
    b[28] = 32;
    b[29] = 48;
    for (unsigned count : {5, 5, 5, 5, 8}) {
        b.push_back(uint8_t(count));
        b.resize(b.size() + count * 2, 0xff);
    }
    unsigned regs = b.size();
    b.resize(regs + 114 + 2);
    write(b, regs, 0x10280);
    write(b, regs + 18, 0x11000);
    write(b, regs + 24, 0x1036c);
    b[regs + 28] = 14;
    write(b, regs + 44, 0x10250);
    seal(b);
    return b;
}

static Bytes tagged()
{
    Bytes b(12);
    b[3] = 2;
    // Bits 8..19 are version, not tag. Packets can arrive in any order.
    Bytes protocol(24), other(5), regs(28), geometry(8);
    write(protocol, 0, 160u << 20 | 0xabc18);
    write(protocol, 4, 0x1036c);
    protocol[8] = 16;
    protocol[10] = 1; // frame_data_support precedes the unaligned touch address
    write(protocol, 11, 0x10250);
    write(other, 0, 0xabc00005);
    write(regs, 0, 120u << 20 | 0x23a1c);
    write(regs, 4, 0x10280);
    write(regs, 22, 0x11000);
    write(geometry, 0, 20u << 20 | 0xdef08);
    geometry[4] = 32;
    geometry[5] = 48;
    for (auto &packet : {protocol, other, regs, geometry}) b.insert(b.end(), packet.begin(), packet.end());
    b.resize(b.size() + 2);
    seal(b);
    return b;
}

static Controller read(const Bytes &b)
{
    return Controller::decode(b.data(), b.size());
}

static void valid(const Bytes &b, unsigned header)
{
    auto map = read(b);
    assert(map.command == 0x10280 && map.frame == 0x1036c && map.headerBytes == header);
}

static void invalid(Bytes b)
{
    seal(b);
    auto map = read(b);
    assert(!map.command && !map.frame && !map.headerBytes);
}

static void controllers()
{
    auto old = legacy(), current = tagged();
    valid(old, 14);
    valid(current, 16);
    assert(!Controller::decode(nullptr, 512).command);
    for (const auto &b : {old, current}) {
        for (unsigned n = 0; n < b.size(); ++n) {
            Bytes cut(b.begin(), b.begin() + n);
            assert(!read(cut).command);
            if (n >= 4) invalid(cut);
        }
        for (unsigned i = 0; i < b.size(); ++i) {
            auto bad = b;
            bad[i] ^= 1;
            assert(!read(bad).command);
        }
        auto unaligned = b;
        unaligned.insert(unaligned.begin(), 0xee);
        assert(Controller::decode(unaligned.data() + 1, b.size()).command == 0x10280);
        auto wrong = b;
        wrong[3] = b[3] == 2 ? 1 : 2;
        invalid(wrong);
        wrong[3] = 3;
        invalid(wrong);
    }
    for (unsigned i : {28, 29, 32, 43, 54, 65, 76}) {
        auto b = old;
        b[i]++;
        invalid(b);
    }
    for (unsigned i : {93, 111, 137}) {
        auto b = old;
        write(b, i, 0);
        invalid(b);
    }
    old.resize(512, 0xff);
    seal(old);
    valid(old, 14);
    old.push_back(0);
    invalid(old);
    for (unsigned i : {12, 41, 69}) {
        auto b = current;
        for (unsigned n : {0u, 1u, 2u, 3u, unsigned(b[i] - 1), 255u}) {
            auto shortPacket = b;
            shortPacket[i] = uint8_t(n);
            invalid(shortPacket);
        }
        b.insert(b.end() - 2, current.begin() + i, current.begin() + i + current[i]);
        invalid(b);
        b = current;
        b[i + 3] ^= 0x80;
        invalid(b);
    }
    for (unsigned i : {23, 45, 63}) {
        auto b = current;
        write(b, i, 0);
        invalid(b);
    }
    for (uint8_t trailing : {1, 2, 3}) {
        // A short unknown packet must not use even one byte of the enclosing checksum.
        auto partial = current;
        partial.insert(partial.end() - 2, trailing, 0xff);
        partial[current.size() - 2] = trailing;
        invalid(partial);
    }
    current[74] = 32;
    invalid(current);
}

static void records()
{
    const Controller chip = read(tagged());
    trace::Scan t;
    for (unsigned tx = 0; tx < 32; ++tx)
        for (unsigned rx = 0; rx < 48; ++rx) t.put(tx, rx, int(tx * 48 + rx) - 766);
    t.put(0, 0, -32768);
    t.put(31, 47, 32767);
    auto r = t.records();
    auto m = r.samples(chip);
    assert(m && m.signal(0, 0) == -32768 && m.signal(31, 47) == 32767);
    for (int i = 1; i < 1535; ++i) assert(m.signal(i / 48, i % 48) == i - 766);
    assert(!m.signal(32, 0) && !m.signal(0, 48));
    assert(!r.samples({}) && !r.samples({0x10280, 0x10360, 16}));
    for (Transfer *op : {&r.select, &r.ack, &r.ready, &r.mutual, &r.self, &r.clear}) {
        const auto original = *op;
        op->address++;
        assert(!r.samples(chip));
        *op = original;
        for (unsigned n = 0; n <= original.bytes + 1; ++n) {
            op->bytes = n;
            assert(bool(r.samples(chip)) == (n == original.bytes));
        }
        *op = original;
        op->data = nullptr;
        assert(!r.samples(chip));
        *op = original;
    }
    for (unsigned i = 0; i < 7; ++i) {
        t.command[i] ^= 1;
        assert(!r.samples(chip));
        t.command[i] ^= 1;
    }
    for (uint8_t *p : {&t.ack[1], &t.ready, &t.clear}) {
        *p ^= 1;
        assert(!r.samples(chip));
        *p ^= 1;
    }
    for (unsigned mode : {0, 0x81}) {
        t.command[4] = uint8_t(mode);
        t.command[5] = uint8_t(0x95 + mode);
        t.command[6] = uint8_t((0x95 + mode) >> 8);
        assert(validSum(t.command + 2, 5));
        m = r.samples(chip);
        assert(!m && !m.signal(0, 0));
    }
}

int main()
{
    controllers();
    records();
    std::puts("GT9966: both IC layouts and DIFF transaction boundaries passed");
}
