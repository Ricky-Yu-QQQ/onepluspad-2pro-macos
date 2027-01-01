// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic TX-major snapshots through the same slot and report code as TouchScreen.cpp.
#include "record.h"
#include "IvyContacts.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>

using namespace ivy::gt9966;
using namespace sm8750touch;
static_assert(kScreenPhysW == 1240 && kScreenPhysH == 1860 && kScreenReportBytes == 49);

struct Replay {
    NativeRouter router{};
    NativeOut out{};
    Contacts model;
    trace::Scan scan;
    bool update(const NativeContact *p, unsigned n, int32_t w, int32_t h)
    {
        assert(w == 26880 && h == 40320);
        nativeUpdate(router, p, n, w, h, out);
        assert(!router.full);
        return out.noteCount != 0;
    }
    bool hold(unsigned n)
    {
        nativeHold(router, n, out);
        return out.noteCount != 0;
    }
    bool step()
    {
        return model.replay(scan.records().samples({0x10280, 0x1036c, 16}), *this);
    }
    const uint8_t *slot(unsigned s, unsigned report = 0) const
    {
        assert(report < out.count && out.report[report][0] == 1 && s < 8);
        const uint8_t *p = out.report[report] + 1 + s * 6;
        assert(p[1] == s + 1);
        return p;
    }
    void cancelled(unsigned n) const
    {
        assert(router.blocked && router.full == 0 && router.ups == 0);
        assert(out.count == 2 && out.noteCount == n);
        for (unsigned i = 0; i < n; ++i) {
            assert(slot(i)[0] == 15 && slot(i, 1)[0] == 4);
            assert(out.notes[i].kind == NativeNoteKind::cancel);
        }
    }
};

static void geometry()
{
    unsigned dimensions = 0;
    const auto &d = kScreenDescriptor;
    for (unsigned i = 0; i + 2 < d.length; i += 1 + (d.bytes[i] & 3)) {
        if (d.bytes[i] != 0x46) continue;
        assert(le16(d.bytes + i + 1) == (dimensions % 2 ? 1860 : 1240));
        ++dimensions;
    }
    assert(dimensions == 16);
    Replay t;
    t.scan.put(0, 0, 225);
    t.scan.put(31, 47, 32767);
    assert(t.step() && t.router.downs == 2);
    for (unsigned i : {0u, 1u}) {
        auto p = t.slot(i);
        assert(p[0] == 7 && le16(p + 2) == i * 32767 && le16(p + 4) == i * 32767);
    }
    t.scan = {};
    assert(t.step() && t.router.ups == 2 && t.slot(0)[0] == 4);
    assert(!t.step() && t.out.count == 0);
    t.scan.put(8, 1, 300);
    assert(t.step());
    // 8 * 26879 / 31 = 6936 + 16/31. Rounding must precede HID scaling.
    assert(le16(t.slot(0) + 2) == 6937u * 32767 / 26879);
    t.scan = {};
    assert(t.step());
    // Weights 300:100 after the noise floor. Round on the panel then truncate in screenScale.
    t.scan.put(5, 28, 318);
    t.scan.put(6, 28, 118);
    t.scan.put(4, 28, 18);
    t.scan.put(6, 29, -32768);
    assert(t.step());
    auto p = t.slot(0);
    unsigned x = (21 * 26879 + 62) / 124, y = (28 * 40319 + 23) / 47;
    assert(le16(p + 2) == x * 32767 / 26879 && le16(p + 4) == y * 32767 / 40319);
}

static void tracking()
{
    Replay t;
    t.scan.put(15, 15, 224);
    assert(!t.step() && !t.out.count);
    t.scan.put(15, 15, 225);
    assert(t.step() && t.router.downs == 1);
    unsigned x = le16(t.slot(0) + 2);
    t.scan.put(15, 15, 180);
    t.scan.put(16, 15, 180);
    assert(!t.step() && t.out.count == 1 && le16(t.slot(0) + 2) > x);
    t.scan.put(15, 15, 0);
    t.scan.put(16, 15, 179);
    assert(t.step() && t.router.ups == 1 && t.slot(0)[0] == 4);
    t.scan.put(16, 15, 181);
    assert(!t.step() && !t.out.count);
    t.scan.put(16, 15, 300);
    assert(t.step());
    x = le16(t.slot(0) + 2);
    // A later finger sorts before the first. Its presence must not change slot zero.
    t.scan.put(1, 10, 500);
    for (unsigned i = 0; i < 256; ++i) {
        t.scan.put(1, 10, (i & 1) ? 0 : 500);
        assert(t.step() && t.slot(1)[0] == ((i & 1) ? 4 : 7));
        assert(t.slot(0)[0] == 7 && le16(t.slot(0) + 2) == x);
    }
    // Discontinuous jump: lift and fresh ID, not a swipe across the display.
    t.scan.put(16, 15, 0);
    t.scan.put(31, 1, 500);
    assert(t.step() && t.slot(0)[0] == 4 && t.slot(1)[0] == 7);
    assert(t.router.downs == 131 && t.router.ups == 130);
}

static void losses()
{
    Replay t;
    t.scan.put(12, 13, 500);
    assert(t.step());
    t.scan.ack[1] = 0;
    assert(t.step());
    t.cancelled(1);
    assert(!t.step() && t.router.blocked && !t.out.count);
    t.scan.ack[1] = 0x80;
    for (int value : {19, -19, 220, 310}) {
        t.scan.put(12, 13, value);
        assert(!t.step() && t.router.blocked && !t.out.count);
    }
    t.scan.put(12, 13, -18);
    assert(!t.step() && !t.router.blocked && !t.out.count);
    t.scan.put(12, 13, 224);
    assert(!t.step() && !t.out.count);
    t.scan.put(12, 13, 225);
    assert(t.step() && t.router.downs == 2);
    assert(t.router.cancels == 1 && t.router.ups == 0);
}

static void topology()
{
    for (bool split : {true, false}) {
        Replay t;
        t.scan.put(10, 10, 250);
        t.scan.put(10, 12, 250);
        t.scan.put(10, 11, split ? 19 : 18);
        assert(t.step() && t.router.downs == (split ? 1u : 2u));
        t.scan.put(10, 11, split ? 18 : 19);
        assert(t.step());
        t.cancelled(split ? 1 : 2);
    }
    Replay t;
    t.scan.put(0, 47, 250);
    t.scan.put(1, 0, 250);
    t.scan.put(2, 1, 250);
    assert(t.step() && t.router.downs == 3);
    t.scan = {};
    for (unsigned i = 0; i < 1536; ++i) t.scan.put(i / 48, i % 48, 32767);
    assert(t.step());
    t.cancelled(3);

    Replay large;
    // Traverse an entire connected grid without recursion or arithmetic overflow.
    for (unsigned i = 0; i < 1536; ++i)
        large.scan.put(i / 48, i % 48, i < 149 ? 32767 : 179);
    assert(large.step() && !large.router.blocked);
    large.scan.put(3, 5, 180);
    assert(large.step());
    large.cancelled(1);
}

static void capacity()
{
    for (unsigned n : {6u, 7u, 8u}) {
        Replay t;
        for (unsigned i = 0; i < n; ++i) t.scan.put(2 * i, 4, 300);
        assert(t.step() && t.router.downs == n);
        t.scan.put(0, 4, 0);
        t.scan.put(21, 4, 300);
        if (n != 8) t.scan.put(23, 4, 300);
        assert(t.step());
        if (n == 6) {
            assert(!t.router.blocked && t.router.downs == 8 && t.router.ups == 1);
            assert(t.slot(0)[0] == 4 && t.slot(6)[0] == 7 && t.slot(7)[0] == 7);
        } else t.cancelled(n);
    }
    Replay t;
    for (unsigned i = 0; i < 9; ++i) t.scan.put(4, i * 2, 300);
    assert(!t.step() && !t.out.count && t.router.blocked && !t.router.downs);
    t.scan = {};
    assert(!t.step() && !t.router.blocked);
}

int main()
{
    geometry();
    tracking();
    losses();
    topology();
    capacity();
    std::puts("Ivy contact replay: geometry, drag, cancellation, topology and capacity passed");
}
