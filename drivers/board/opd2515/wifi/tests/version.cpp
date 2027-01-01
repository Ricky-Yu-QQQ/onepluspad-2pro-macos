// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IvyFrames.h"
#include "IvyHtt.h"
#include <memory>

using namespace ivy::wlan;
using namespace ivy::wlan::test;
using Event = VersionEvent;

static void empty(const Event &e, Event::Kind kind) {
    assert(e.kind == kind && !e.major && !e.minor);
}

static void confirmations() {
    alignas(4) uint8_t data[12]{};
    uint8_t *p = data + 1;
    auto decode = [&](uint32_t n) {
        return Event::decode({Message::Payload, 0x300, p, n});
    };
    for (unsigned major = 0; major < 256; ++major) {
        for (unsigned minor = 0; minor < 256; ++minor) {
            p[1] = uint8_t(minor);
            p[2] = uint8_t(major);
            auto event = decode(4);
            assert(event.kind == (major == 3 ? Event::Compatible : Event::WrongMajor));
            assert(event.major == major && event.minor == minor);
        }
    }
    p[2] = 3;
    for (unsigned i = 1; i < 256; ++i) {
        p[0] = uint8_t(i);
        empty(decode(4), Event::Other);
        p[0] = 0;
        p[3] = uint8_t(i);
        empty(decode(4), Event::Unsupported);
        p[3] = 0;
    }
    for (unsigned i : {0, 1, 2, 3, 5, 6, 7}) empty(decode(i), Event::Invalid);
    empty(Event::decode({Message::Payload, 0x300, nullptr, 4}), Event::Invalid);
    empty(Event::decode({Message::Invalid}), Event::Invalid);
    for (auto state : {Message::Credits, Message::Wait, Message::Diagnostic, Message::Advanced})
        empty(Event::decode({state, 0x300, p, 4}), Event::Other);
}

static void exchange(bool direct) {
    auto windows = Radio::standard;
    windows.firmwareCaps = direct ? 2 : 0;
    auto radio = std::make_unique<Radio>(windows);
    auto &r = *radio;
    assert(Event::request(r.t).state == Transfer::Invalid);
    r.connect();
    const auto sent = Event::request(r.t);
    assert(sent.state == Transfer::Done && sent.count == 12);
    r.take(4, 1, {0, 0, 0, 0}, 0);
    assert(r.t.reap(4).count == 1);
    const Bytes reply{0, 149, 3, 0};
    empty(Event::decode(r.put(2, frame(8, reply))), Event::Other);
    auto receive = [&](const Bytes &data) { return Event::decode(r.put(1, frame(1, data))); };
    auto good = receive(reply);
    // htt.h:368–374,584–608 counts words. The host writer in dp_htt.c:437 uses 4.
    // Both illustrative extensions are outside our plain reply profile.
    empty(receive({0, 149, 3, 0, 5, 1, 1, 0}), Event::Unsupported);
    empty(receive({0, 149, 3, 0, 5, 1, 2, 0}), Event::Unsupported);
    empty(receive({0, 149, 3, 0, 5, 4, 1, 0}), Event::Unsupported);
    empty(receive({0, 149, 3, 0, 5, 4, 2, 0}), Event::Unsupported);
    empty(receive({0, 149, 3}), Event::Invalid);
    auto wrong = receive({0, 0, 4, 0});
    assert(wrong.kind == Event::WrongMajor && wrong.major == 4);
    assert(good.kind == Event::Compatible && good.major == 3 && good.minor == 149);

    // Occupy the data uplink without reaping. A busy submission never takes a sequence number.
    const unsigned slots = r.pipe(4).queue.entries - 1;
    const uint8_t payload[] = {7, 1, 2, 3};
    for (unsigned i = 0; i < slots; ++i)
        assert(r.t.send(0x300, payload, sizeof payload).state == Transfer::Done);
    const auto before = r.t.protocol().ep[1].sequence;
    auto blocked = Event::request(r.t);
    assert(blocked.state == Transfer::Wait && !blocked.count && r.t.protocol().ep[1].sequence == before);
    for (unsigned i = 0; i < slots; ++i) r.take(4, 1, {7, 1, 2, 3}, uint8_t(i + 1));
    assert(r.t.reap(4).count == slots);
    assert(Event::request(r.t).state == Transfer::Done);
    r.take(4, 1, {0, 0, 0, 0}, uint8_t(slots + 1));
}

int main() {
    confirmations();
    exchange(false);
    exchange(true);
}
