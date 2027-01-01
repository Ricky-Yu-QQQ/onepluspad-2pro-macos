// SPDX-License-Identifier: BSD-2-Clause-Patent
// Compile the native reader without ErhaiWifiBoard.h. Literal event words from the common
// wire format (OPPO ffca9066 wmi.h:99–112, wmi_unified.h:3336–3453, wmi_services.h:146,368).
#include "WifiWmiService.h"
#include <cassert>
#include <cstdio>

using namespace sm8750wifi;

static void word(uint8_t *p, unsigned n, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) p[n * 4 + i] = uint8_t(v >> (i * 8));
}

int main()
{
    alignas(4) uint8_t raw[1 + 4 + 4 + 128 + 4 + 128]{};
    uint8_t *event = raw + 1;
    word(event, 0, 0xab000001);
    for (uint32_t n = 0; n < 4; ++n) assert(!wmiEventId(event, n));
    assert(wmiEventId(event, 4) == kWmiEvtServiceReady);
    auto *payload = event + 4;
    word(payload, 0, 0x00200080);
    word(payload, 1, 0x13579bdf);
    word(payload, 10, 3);
    word(payload, 19, 2);
    word(payload, 33, 0x00100080);
    word(payload, 34, 9);
    word(payload, 34 + 24, 4);
    WmiServiceReady info{};
    for (uint32_t n = 0; n < 132; ++n)
        assert(!wmiParseServiceReady(info, payload, n) && !info.seen);
    // These are fields consumed by the shared tolerant parser, not a complete board event.
    assert(wmiParseServiceReady(info, payload, 264));
    assert(info.seen && info.fwBuild == 0x13579bdf && info.rfChains == 3 && info.memRequests == 2);
    assert(info.bitmapSeen && info.serviceBitmap[0] == 9 && info.heBitmapSeen && info.he);
    const uint8_t *at = payload;
    uint32_t n = 263;
    WmiTlvRef t;
    assert(wmiNext(at, n, t) && t.tag == kWmiTagServiceReadyEvent && n == 131);
    assert(!wmiNext(at, n, t) && at == payload + 132 && n == 131);
    ++n;
    assert(wmiNext(at, n, t) && t.tag == kWmiTagArrayUint32 && !n && !wmiNext(at, n, t));

    word(event, 0, 0xe3000003);
    assert(wmiEventId(event, 28) == kWmiEvtServiceAvailable);
    word(payload, 0, 0x022f0014);
    word(payload, 1, 128);
    for (unsigned bit = 0; bit < 128; ++bit) {
        for (unsigned i = 0; i < 4; ++i) word(payload, i + 2, i == bit / 32 ? 1u << (bit % 32) : 0);
        assert(!wmiParseServiceAvailable(info, payload, 23));
        assert(wmiParseServiceAvailable(info, payload, 24) && info.db2dbm == (bit == 50));
    }
    std::puts("native WMI reader without board inputs passed");
}
