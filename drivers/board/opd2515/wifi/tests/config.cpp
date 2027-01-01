// SPDX-License-Identifier: BSD-2-Clause-Patent
// Independent wire expectations from the ICNSS2 encoder and the WCN7750 HAL table.
#include "IvyConfig.h"
#include <cassert>
#include <cstring>
#include <memory>
#include <vector>

using namespace ivy::wlan;
using namespace sm8750wifi;
using Bytes = std::vector<uint8_t>;

static Bytes expected(bool direct, const char *name) {
    Bytes b{0, 0xcd, 0xab, 0x23, 0, 0, 0};
    auto field = [&](unsigned tag, unsigned n) {
        b.insert(b.end(), {uint8_t(tag), uint8_t(n), uint8_t(n >> 8)});
    };
    auto words = [&](std::initializer_list<unsigned> row) {
        for (auto x : row)
            for (unsigned i = 0; i < 4; ++i) b.push_back(x >> (8 * i));
    };
    field(0x10, strlen(name));
    b.insert(b.end(), name, name + strlen(name));
    field(0x11, 181);
    b.push_back(9);
    const unsigned counts[] = {direct ? 8u : 32u, 32, 32, 32, 256, direct ? 16u : 0u, 32, 32, 32};
    const unsigned limits[] = {2048, 2048, 3520, 3520, 256, direct ? 256u : 2048u, 16384, 2048, 16384};
    const unsigned dirs[] = {2, 1, 1, 2, 2, 1, 3, 1, 3};
    for (unsigned i = 0; i < 9; ++i) words({i, dirs[i], counts[i], limits[i], i == 4 ? 8u : 0u});
    field(0x12, direct ? 217 : 193);
    b.push_back(direct ? 18 : 16);
    for (unsigned s : {0x104, 0x102, 0x101, 0x103, 0x100}) words({s, 2, 3, s, 1, 2});
    words({1, 2, direct ? 4u : 0u, 1, 1, 2, 0x300, 2, 4, 0x300, 1, 1, 0x107, 1, 7});
    if (direct) words({0x700, 2, 0, 0x700, 1, 5});
    words({0, 0, 0});
    field(0x17, direct ? 153 : 145);
    b.push_back(direct ? 38 : 36);
    words({0xa3b04c, 0xa3b054, 0xa3b05c, 0xa3b064, 0xa3b06c, 0xa3b074, 0xa3b07c, 0xa3b084,
           0xa3b08c, 0xa3b028, 0xa3b020, 0xa3b0ac, 0xa46000, 0xa46008, 0xa46010, 0xa46018,
           0xa46020, 0xa370b8, 0xa37010, 0xa370cc, 0xa370d4, 0xa370dc, 0xa370e4, 0xa370ec,
           0xa370f4, 0xa370fc, 0xa37104, 0x1b80400, 0x1b83400, 0x1b8340c, 0x1b85400,
           0x1b8540c, 0x1b86400, 0x1b88400});
    if (direct) words({0x1b8b400, 0x1b8b40c});
    words({0x1b8f400, 0x1b8f40c});
    b[5] = b.size() - 7;
    b[6] = (b.size() - 7) >> 8;
    return b;
}

static unsigned request(Bytes &b, unsigned capacity, const Memory &mem, const char *name) {
    QmiWriter w;
    qmiBegin(w, b.data(), capacity, kQmiRequest, 0xabcd, kWlfwWlanCfg);
    configuration(w, mem, name);
    return qmiEnd(w);
}

int main() {
    alignas(64) static uint8_t arena[3 * 1024 * 1024];
    Windows w{0xb0200000, 0xb1000000, 0, 0xb01fb000, 16384, 0};
    Bytes b(600);
    auto invalid = std::make_unique<Memory>(arena, 4096, w);
    assert(!invalid->bytesUsed() && !request(b, b.size(), *invalid, "ivy"));
    invalid.reset();
    for (bool direct : {false, true}) {
        w.firmwareCaps = direct ? 2 : 0;
        auto mem = std::make_unique<Memory>(arena, sizeof arena, w);
        assert(mem->bytesUsed() && !request(b, b.size(), *mem, nullptr));
        for (const char *bad : {"", "a\x1f", "\x7f", "\xff", "0123456789abcdefg"})
            assert(!request(b, b.size(), *mem, bad));
        for (const char *name : {"X", "OPD2515", " 123456789abcde~"}) {
            const auto frame = expected(direct, name);
            const unsigned n = frame.size();
            assert(n == (direct ? 570 : 538) + strlen(name));
            for (unsigned i = 0; i < n; ++i) {
                b.assign(n, 0x8d);
                assert(!request(b, i, *mem, name));
                for (unsigned j = i; j < n; ++j) assert(b[j] == 0x8d);
            }
            assert(request(b, n, *mem, name) == n && b == frame);
        }
    }
}
