// SPDX-License-Identifier: BSD-2-Clause-Patent
// Include the native protocol in isolation. No Erhai board header, CE or PCIe configuration on this path.
#include "WifiHtc.h"
#include <cassert>
#include <cstring>

using namespace sm8750wifi;

static void routes() {
    struct Route { uint32_t service, up, down; };
    constexpr Route expected[] = {{0x104, 3, 2}, {0x102, 3, 2}, {0x101, 3, 2}, {0x103, 3, 2},
                                  {0x100, 3, 2}, {1, 0, 2}, {0x300, 4, 1}};
    static_assert(kCeServiceCount == 14);
    uint8_t up = 0xff, down = 0xff;
    unsigned i = 0;
    for (auto r : expected) {
        assert(linkdetail::pipesOf(r.service, up, down) && up == r.up && down == r.down);
        auto &u = kCeServices[i++];
        auto &d = kCeServices[i++];
        assert(u.service == r.service && u.dir == 2 && u.pipe == r.up);
        assert(d.service == r.service && d.dir == 1 && d.pipe == r.down);
    }
    assert(!linkdetail::pipesOf(0, up, down) && !linkdetail::pipesOf(0x301, up, down));
}

int main() {
    routes();
    Htc h;
    htcBegin(h);
    // The shared codec still accepts the short legacy form. ICNSS2's host requires the extended one.
    const uint8_t legacy[] = {0, 0, 8, 0, 0, 0, 0, 0, 1, 0, 20, 0, 0, 1, 8, 0};
    auto old = htcReceive(h, legacy, sizeof legacy);
    assert(old.kind == kHtcControl && htcParseReady(h, old.payload, old.length));
    assert(h.credits == 20 && !h.version && !h.bundle);
    htcBegin(h);
    assert(!h.rx && !h.credits && !h.ready && h.ep[0].used && !h.ep[0].ulPipe && h.ep[0].dlPipe == 2);
    const uint8_t ready[] = {0, 0, 12, 0, 0, 0, 0, 0, 1, 0, 255, 1, 0, 2, 9, 0, 1, 4, 0, 0};
    auto r = htcReceive(h, ready, sizeof ready);
    assert(r.kind == kHtcControl && r.message == 1 && htcParseReady(h, r.payload, r.length));
    assert(h.credits == 511 && h.creditSize == 512 && h.endpoints == 9 && h.version == 1 && h.bundle == 4);
    uint8_t msg[513]{};
    const uint8_t htt[] = {2, 0, 0, 3, 8, 0, 0, 0};
    const uint8_t wmi[] = {2, 0, 0, 1, 0, 255, 0, 0};
    const uint8_t setup[] = {5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    assert(!htcBuildConnect(msg, 7, kSvcWmiControl, 23, true));
    assert(htcBuildConnect(msg, sizeof msg, kSvcHttData, 0, false) == sizeof htt && !std::memcmp(msg, htt, sizeof htt));
    const uint8_t dataAck[] = {3, 0, 0, 3, 0, 1, 0, 1, 0, 0, 0, 0};
    const uint8_t controlAck[] = {3, 0, 0, 1, 0, 8, 0xc0, 0xd, 0, 0, 0, 0};
    HtcConnect data, control;
    assert(htcParseConnectResp(h, dataAck, sizeof dataAck, data) && data.service == 0x300 && data.endpoint == 1);
    assert(htcEndpointOpen(h, data, 4, 1, false, 0) && !h.ep[1].creditFlow && h.ep[1].maxMessage == 256);
    const auto credits = htcAllocatable(h.credits);
    assert(htcBuildConnect(msg, sizeof msg, kSvcWmiControl, credits, true) == sizeof wmi);
    assert(!std::memcmp(msg, wmi, sizeof wmi));
    assert(htcParseConnectResp(h, controlAck, sizeof controlAck, control));
    assert(control.service == 0x100 && control.endpoint == 8 && control.maxMessage == 3520);
    assert(htcEndpointOpen(h, control, 3, 2, true, credits));
    assert(htcBuildSetupComplete(msg, sizeof msg) == sizeof setup && !std::memcmp(msg, setup, sizeof setup));
    assert(htcTakeCredits(h, 8, 513) && h.ep[8].credits == 253);
    const uint8_t header[] = {8, 1, 249, 1, 0, 0, 0, 0};
    assert(htcPrepare(h, 8, msg, 505) == 513 && !std::memcmp(msg, header, sizeof header));
    const uint8_t frame[] = {8, 2, 12, 0, 8, 0, 0, 0, 22, 33, 44, 55, 1, 4, 0, 0, 8, 2, 0, 0};
    auto rx = htcReceive(h, frame, sizeof frame);
    assert(rx.kind == kHtcPayload && rx.endpoint == 8 && rx.length == 4 && rx.payload[0] == 22);
    assert(h.ep[8].credits == 255 && h.creditReports == 1 && !h.unexpected);
    assert(htcReceive(h, frame, sizeof frame - 1).kind == kHtcBad);
    assert(h.ep[8].credits == 255 && h.creditReports == 1);
}
