// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compare complete bytes against the A.32 ICNSS2 wire layout, independent of the production TLV reader.
#include "IvyWlfw.h"
#include <cassert>
#include <cstring>
#include <vector>

using namespace ivy::wlan;
using namespace sm8750wifi;
using Bytes = std::vector<uint8_t>;
static_assert(kWlfwService == 0x45 && instance == 0x301);
static_assert(kWlfwInitDoneInd == 0x38 && kWlfwReadyInd == 0x21 && kWlfwCalDoneInd == 0x3e);

static void add(Bytes &b, uint64_t x, unsigned n) {
    while (n--) {
        b.push_back(x & 255);
        x >>= 8;
    }
}

static void field(Bytes &b, uint8_t tag, uint64_t x, unsigned n) {
    b.push_back(tag);
    add(b, n, 2);
    add(b, x, n);
}

template <class Write>
static void check(uint16_t mid, uint16_t expected, Bytes body, Write write) {
    Bytes frame = {0, 0x42, 0x89};
    add(frame, expected, 2);
    add(frame, body.size(), 2);
    frame.insert(frame.end(), body.begin(), body.end());
    for (unsigned shortBy : {0, 1}) {
        Bytes out(frame.size(), 0xb7);
        QmiWriter w;
        qmiBegin(w, out.data(), out.size() - shortBy, kQmiRequest, 0x8942, mid);
        write(w);
        if (shortBy) assert(!qmiEnd(w) && out.back() == 0xb7);
        else assert(qmiEnd(w) == frame.size() && out == frame);
    }
}

static void start() {
    Bytes b;
    field(b, 16, 1, 1);
    field(b, 20, 1, 1);
    field(b, 21, 0x4b4e454c, 4);
    for (unsigned tag : {24, 27, 28, 29, 30, 31, 35, 37}) field(b, tag, 1, 1);
    check(kWlfwIndRegister, 0x20, b, indications);
    check(kWlfwCap, 0x24, {}, [](auto &) {});
    check(kWlfwDeviceInfo, 0x4c, {}, [](auto &) {});
    for (int ddr : {-1, 0, 8}) {
        for (int t : {-500, 4999, 5000, 0}) {
            const Host host(ddr, t ? &t : nullptr);
            const bool delayed = t == -500 || t == 4999;
            b.clear();
            field(b, 16, 1, 4);
            field(b, 20, 1, 1);
            field(b, 26, 0, 1);
            b.insert(b.end(), {31, 48, 0});
            for (uint32_t n : {0xb0000000u, 0x10010000u, 0xd6e00000u, 0xc00000u, 0u, 0u}) add(b, n, 8);
            field(b, 32, 2, 4);
            field(b, 33, 1, 1);
            field(b, 34, 0, 2);
            field(b, 35, 0, 1);
            field(b, 36, 32, 2);
            field(b, 37, 1, 1);
            b.insert(b.end(), {38, 18, 0, 0, 1, 0, 0, 1, 0});
            b.insert(b.end(), 12, 0);
            field(b, 39, 64, 8);
            if (delayed) field(b, 43, 500, 4);
            if (ddr == 8) field(b, 44, 8, 4);
            b.insert(b.end(), {45, 25, 0, 6});
            for (unsigned pin : {16, 65535, 95, 17, 18, 65535}) add(b, pin, 4);
            check(kWlfwHostCap, 0x34, b, [&](auto &w) { host.capabilities(w); });
            b.clear();
            field(b, 1, 7, 4);
            field(b, 16, 0, 1);
            if (delayed) field(b, 18, 500, 4);
            check(kWlfwWlanMode, 0x22, b, [&](auto &w) { host.mode(w, Host::Calibration); });
        }
    }
    b.clear();
    field(b, 1, 0xb7840000, 8);
    field(b, 2, 123456, 4);
    for (auto mid : {kWlfwM3Info, kWlfwAuxUcInfo})
        check(mid, mid == kWlfwM3Info ? 0x3c : 0x5a, b, [](auto &w) { wlfwUcode(w, 0xb7840000, 123456); });
}

static void parts() {
    for (auto kind : {File::Regdb, File::Board, File::Trace}) {
        const bool trace = kind == File::Trace;
        for (uint32_t bytes : {1, 6143, 6144, 6145, 6241, 12288, 125420}) {
            Bytes data(bytes);
            for (uint32_t i = 0; i < bytes; ++i) data[i] = uint8_t(i % 239);
            uint32_t part = 0;
            for (uint32_t at = 0; at < bytes; at += 6144, ++part) {
                uint32_t n = bytes - at < 6144 ? bytes - at : 6144;
                Bytes b;
                if (trace) {
                    field(b, 16, bytes - at, 4);
                    field(b, 17, part, 4);
                } else {
                    field(b, 1, 1, 1);
                    field(b, 16, 0x21, 4);
                    field(b, 17, bytes, 4);
                    field(b, 18, part, 4);
                }
                b.push_back(trace ? 18 : 19);
                add(b, n + 2, 2);
                add(b, n, 2);
                b.insert(b.end(), data.begin() + at, data.begin() + at + n);
                field(b, trace ? 19 : 20, at + n == bytes, 1);
                if (!trace) field(b, 21, kind == File::Regdb ? 4 : 1, 1);
                if (!trace && n == 6144) assert(b.size() + 7 == 6189);
                check(trace ? kWlfwQdssDownload : kWlfwBdfDownload, trace ? 0x44 : 0x25, b, [&](auto &w) {
                    chunk(w, kind, 0x21, bytes, part, [&](uint32_t pos, uint8_t *dest, uint32_t count) {
                        assert(pos == at && n == count);
                        memcpy(dest, data.data() + pos, n);
                        return true;
                    });
                });
            }
            for (auto invalid : {part, UINT32_MAX}) {
                QmiWriter w;
                uint8_t out[8192];
                qmiBegin(w, out, sizeof out, 0, 1, 0x25);
                chunk(w, kind, 0x21, bytes, invalid, [](auto...) { assert(false); return true; });
                assert(!qmiEnd(w));
            }
        }
    }
    uint8_t out[8192];
    for (unsigned n : {0, 6145}) {
        QmiWriter w;
        qmiBegin(w, out, sizeof out, 0, 1, 0x25);
        bool called = false;
        chunk(w, File::Board, 1, n, n ? 1 : 0, [&](uint32_t off, uint8_t *, uint32_t take) {
            called = true;
            assert(off == 6144 && take == 1);
            return false;
        });
        assert(!qmiEnd(w) && called == bool(n));
    }
}

int main() {
    start();
    parts();
}
