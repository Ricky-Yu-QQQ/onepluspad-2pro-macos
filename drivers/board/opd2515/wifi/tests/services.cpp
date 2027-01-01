// SPDX-License-Identifier: BSD-2-Clause-Patent
// The five TLVs in wmi_tlv_defs.h:6127–6133 and both layouts of service bits.
#include "IvyFrames.h"
#include "IvyServices.h"
#include <memory>

using namespace ivy::wlan;
using namespace ivy::wlan::test;
using Event = ServiceEvent;

static void word(Bytes &b, unsigned pos, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) b.at(pos + i) = uint8_t(n >> (i * 8));
}

static Bytes available(unsigned offset, bool enabled) {
    Bytes b(40);
    word(b, 0, 0xac000003);
    word(b, 4, 0x022f0014);
    word(b, 8, offset);
    word(b, 16, enabled ? 1u << 18 : 0);
    word(b, 28, 0x00100008);
    word(b, 36, enabled ? 0 : 1u << 18); // opposite bit in the following range
    return b;
}

static Bytes base(unsigned requests, unsigned modes, bool he = true) {
    Bytes b(336 + 20 * requests + 4 * modes);
    word(b, 0, 0x58000001);
    word(b, 4, 0x00200080);
    word(b, 8, 0x87654321);
    for (unsigned i = 0; i < 6; ++i) word(b, 12 + 4 * i, 0x1212abcd + i);
    word(b, 44, 2);
    word(b, 80, requests);
    word(b, 84, 34);
    word(b, 120, modes);
    word(b, 136, 0x00210038);
    word(b, 196, 0x00100080);
    word(b, 296, he ? 4 : 8);
    word(b, 328, 0x00120000 + 20 * requests);
    unsigned pos = 332;
    for (unsigned i = 0; i < requests; ++i) {
        word(b, pos, 0x00220010);
        word(b, pos + 4, 100 + i);
        word(b, pos + 8, 256 << (i % 3));
        word(b, pos + 12, i % 2);
        word(b, pos + 16, i % 2 ? 0 : 30 + i);
        pos += 20;
    }
    word(b, pos, 0x00100000 + 4 * modes);
    return b;
}

static Event payload(const Bytes &b) {
    return Event::decode({Message::Payload, 0x100, b.data(), uint32_t(b.size())});
}

static void none(const Event &e, Event::Kind kind = Event::Invalid) {
    assert(e.kind == kind && !e.caps.seen && !e.caps.db2dbm && !e.caps.memRequests);
    for (auto i : e.abi) assert(!i);
    for (auto r : e.requests) assert(!r.id && !r.unitBytes && !r.unitInfo && !r.units);
}

static void receive(bool direct, bool enabled) {
    auto w = Radio::standard;
    w.firmwareCaps = direct ? 2 : 0;
    auto radio = std::make_unique<Radio>(w);
    radio->connect();
    auto get = [&](const Bytes &b) {
        return Event::decode(radio->put(2, frame(8, b)));
    };
    auto first = get(available(128, enabled));
    none(get(available(256, !enabled)), Event::Other);
    auto service = get(base(16, 17, !enabled));
    auto zero = get(base(0, 0, enabled));
    // All snapshots survive reuse of the single transport receive buffer.
    assert(first.kind == Event::Available && first.caps.db2dbm == enabled && !first.caps.seen);
    assert(service.kind == Event::NeedsMemory && service.caps.seen && service.caps.he == !enabled);
    assert(service.caps.memRequests == 16 && service.caps.dbsHwModes == 17);
    assert(service.caps.rfChains == 2 && service.caps.scanChannels == 34 && service.caps.fwBuild == 0x87654321);
    for (unsigned i = 0; i < 6; ++i) assert(service.abi[i] == 0x1212abcd + i);
    for (unsigned i = 0; i < 16; ++i) {
        auto req = service.requests[i];
        assert(req.id == 100 + i && req.unitBytes == (256u << (i % 3)));
        assert(req.unitInfo == i % 2 && req.units == (i % 2 ? 0 : 30 + i));
    }
    assert(zero.kind == Event::Base && zero.caps.he == enabled && !zero.caps.memRequests && !zero.caps.dbsHwModes);
    none(get({2, 0, 0, 0}), Event::Other); // WMI_READY is a later, distinct event
    none(Event::decode(radio->put(1, frame(1, base(0, 0)))), Event::Other);
    assert(radio->t.state() == Transport::Established);
}

static void invalid() {
    none(Event::decode({Message::Invalid}));
    none(Event::decode({Message::Credits}), Event::Other);
    none(Event::decode({Message::Payload, 0x100, nullptr, 336}));
    none(payload(base(17, 0)));
    none(payload(available(0, true)));

    for (auto b : {base(2, 3), available(128, true), available(256, true)}) {
        for (size_t n = 0; n < b.size(); ++n) none(payload(Bytes(b.begin(), b.begin() + n)));
        b.push_back(0);
        none(payload(b));
    }
    for (auto n : {128u, 256u}) {
        auto a = available(n, true);
        a.pop_back();
        word(a, 28, 0x00100007);
        none(payload(a));
        a.resize(32);
        word(a, 28, 0x00100000);
        assert(payload(a).kind == (n == 128 ? Event::Available : Event::Other));
        a[6] ^= 1;
        none(payload(a));
    }
    // Last request in a pair, counts and the two separate UINT32 arrays.
    for (unsigned offset : {4, 6, 80, 120, 136, 138, 196, 198, 328, 330, 332, 334, 352, 354, 372, 374}) {
        Bytes b = base(2, 3);
        b[offset] ^= 4;
        none(payload(b));
    }
    for (unsigned offset : {80, 120}) {
        auto b = base(0, 0);
        word(b, offset, 1u << 30);
        none(payload(b));
    }
    // Enlarge one field while keeping all later tags and total length consistent.
    for (unsigned offset : {4, 136, 196, 328, 332, 352}) {
        auto extended = base(1, 0);
        extended.insert(extended.begin() + offset + 4 + extended[offset], 1, 0);
        ++extended[offset];
        if (offset == 332) ++extended[328];
        none(payload(extended));
    }
    auto shortRequest = base(1, 0);
    shortRequest[332] = 12; // extra unclaimed word inside the outer array
    none(payload(shortRequest));
    auto segment = available(128, true);
    segment.insert(segment.begin() + 28, 4, 0);
    segment[4] += 4;
    none(payload(segment));
    auto a = base(1, 2);
    a.insert(a.begin(), 0);
    auto single = Event::decode({Message::Payload, 0x100, a.data() + 1, uint32_t(a.size() - 1)});
    assert(single.kind == Event::NeedsMemory && single.requests[0].units == 30);
    auto extra = base(0, 0);
    extra.insert(extra.end(), {0, 0, 16, 0});
    none(payload(extra));
}

int main() {
    for (bool direct : {false, true})
        for (bool enabled : {false, true}) receive(direct, enabled);
    invalid();
}
