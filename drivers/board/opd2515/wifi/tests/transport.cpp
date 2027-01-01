// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IvyFrames.h"
#include <memory>

using namespace ivy::wlan;
using namespace ivy::wlan::test;
constexpr uint16_t wmi = 0x100, htt = 0x300;

static Transfer send(Radio &r, uint16_t service, const Bytes &payload) {
    return r.t.send(service, payload.data(), uint32_t(payload.size()));
}

static void bad(Radio &r, unsigned pipe, const Bytes &msg) {
    const auto before = r.t.protocol();
    assert(r.put(pipe, msg).state == Message::Invalid && r.t.state() == Transport::Stopped);
    assert(r.t.protocol().tx == before.tx && r.t.protocol().ep[8].credits == before.ep[8].credits);
    assert(r.t.receive(2).state == Message::Invalid && r.t.reap(0).state == Transfer::Invalid);
    assert(send(r, wmi, {1}).state == Transfer::Invalid && r.t.protocol().tx == before.tx);
}

static void handshake() {
    {
        auto invalid = std::make_unique<Queues>(nullptr, Radio::size, Radio::standard);
        Transport t(*invalid);
        assert(t.state() == Transport::Stopped);
        assert(t.receive(1).state == Message::Invalid);
    }
    {
        auto x = std::make_unique<Radio>();
        auto *fault = x->inject(2, ready());
        fault[1] = 8;
        assert(x->t.receive(2).state == Message::Invalid && x->t.state() == Transport::Stopped);
    }
    auto r = std::make_unique<Radio>();
    assert(r->t.receive(2).state == Message::Wait);
    assert(send(*r, wmi, {2}).state == Transfer::Invalid);
    assert(r->t.receive(0).state == Message::Invalid && r->t.reap(5).state == Transfer::Invalid);
    auto *status = r->inject(2, ready());
    status[2] = 0;
    assert(r->t.receive(2).state == Message::Wait && !r->t.protocol().rx);
    status[2] = 20;
    assert(r->t.receive(2).state == Message::Advanced && r->t.state() == Transport::AwaitHtt);
    bad(*r, 2, ack(1, 1, 2048));

    for (const auto &wrong : {Bytes{0}, frame(0, {1, 0, 1, 0, 0, 2, 9, 0}), ready(0), ready(1, 0),
                              ack(1, 1, 256), frame(0, {1, 0, 1, 0, 0, 2, 2, 0, 1, 0, 0, 0})}) {
        auto x = std::make_unique<Radio>();
        bad(*x, 2, wrong);
    }
    {
        auto x = std::make_unique<Radio>();
        auto h = ack(3, 1, 2048), w = ack(1, 8, 3520);
        h[17] = w[17] = 1;  // target supports LookAheadV2, the host did not request it
        assert(x->put(2, ready()).state == Message::Advanced);
        x->take(0, 0, {2, 0, 0, 3, 8, 0, 0, 0}, 0);
        assert(x->put(2, h).state == Message::Advanced);
        x->take(0, 0, {2, 0, 0, 1, 0, 4, 0, 0}, 1);
        assert(x->put(2, w).state == Message::Advanced && x->t.state() == Transport::Established);
    }
    for (auto index : {0, 1, 2, 12, 13, 16}) {
        auto x = std::make_unique<Radio>();
        assert(x->put(2, ready()).state == Message::Advanced);
        auto m = ack(3, 1, 2048);
        m[index] = index == 13 ? 9 : 1;
        bad(*x, 2, m);
    }
    {
        auto x = std::make_unique<Radio>();
        assert(x->put(2, ready()).state == Message::Advanced);
        assert(x->put(2, ack(3, 1, 2048)).state == Message::Advanced);
        auto early = ack(1, 8, 2048);
        early[0] = 1;
        bad(*x, 1, early);
    }
    for (auto reply : {ack(3, 8, 256), ack(3, 0, 256), ack(3, 1, 8), ack(3, 1, 4097)}) {
        auto x = std::make_unique<Radio>();
        auto msg = ready();
        msg[14] = 8;
        assert(x->put(2, msg).state == Message::Advanced);
        bad(*x, 2, reply);
    }
    for (auto msg : {ack(1, 1, 3520), ack(3, 2, 3520), ready()}) {
        auto x = std::make_unique<Radio>();
        assert(x->put(2, ready()).state == Message::Advanced);
        assert(x->put(2, ack(3, 1, 256)).state == Message::Advanced);
        bad(*x, 2, msg);
    }
}

static void exchange() {
    auto x = std::make_unique<Radio>();
    auto &r = *x;
    r.connect(4, 512, 513);
    assert(r.t.reap(2).state == Transfer::Invalid && r.t.receive(5).state == Message::Invalid);
    assert(send(r, 1, {1}).state == Transfer::Invalid && r.t.send(wmi, nullptr, 1).state == Transfer::Invalid);
    assert(send(r, htt, Bytes(249)).state == Transfer::Invalid && send(r, wmi, Bytes(506)).state == Transfer::Invalid);
    const Bytes cmd{1, 7, 8, 13};
    assert(r.t.send(wmi, cmd.data(), 0).state == Transfer::Invalid);
    assert(send(r, wmi, cmd).count == 12);
    r.take(3, 8, cmd, 0, 0);  // three remaining, threshold ceil(513/512) = two
    assert(send(r, wmi, cmd).count == 12);
    r.take(3, 8, cmd, 1, 1);
    const Bytes big(505, 0xcc);
    assert(send(r, wmi, big).count == 513);
    r.take(3, 8, big, 2, 1);
    assert(!r.t.protocol().ep[8].credits && r.t.reap(3).count == 3);
    assert(send(r, wmi, cmd).state == Transfer::Wait && r.t.protocol().ep[8].sequence == 3);
    assert(r.put(2, frame(0, {}, report(8, 1))).state == Message::Credits);
    assert(send(r, wmi, big).state == Transfer::Wait && r.t.protocol().ep[8].credits == 1);
    auto m = r.put(1, frame(1, cmd, {1, 4, 0, 0, 8, 1, 0, 0, 1, 8, 0, 0, 8, 1, 0, 0, 8, 1, 0, 0}));
    assert(m.state == Message::Payload && m.service == htt && m.length == 4 && !std::memcmp(m.data, cmd.data(), 4));
    assert(r.t.protocol().ep[8].credits == 4);
    assert(send(r, wmi, cmd).count == 12);
    r.take(3, 8, cmd, 3, 0);
    const Bytes data(248, 0x5a);
    for (unsigned j = 0; j < 521; ++j) {
        assert(send(r, htt, data).count == 256);
        r.take(4, 1, data, uint8_t(j));
        assert(r.t.reap(4).count == 1 && r.t.protocol().ep[8].credits == 3);
        auto inbound = r.put(1, frame(1, data));
        assert(inbound.state == Message::Payload && inbound.service == htt && inbound.length == 248);
        assert(!std::memcmp(inbound.data, data.data(), data.size()));
    }
    bad(r, 2, frame(8, Bytes(506)));
    auto other = std::make_unique<Radio>();
    other->connect();
    *other->pipe(3).queue.theirs = 1;
    assert(other->t.reap(3).state == Transfer::Invalid && other->t.state() == Transport::Stopped);
}

static void pressure() {
    auto x = std::make_unique<Radio>();
    auto &r = *x;
    r.connect(400, 512);
    const Bytes b(3512, 0xf2);
    assert(send(r, wmi, Bytes(3513)).state == Transfer::Invalid);
    for (unsigned j = 0; j < 31; ++j) assert(send(r, wmi, b).count == 3520);
    const auto &ep = r.t.protocol().ep[8];
    assert(send(r, wmi, b).state == Transfer::Wait && ep.credits == 38 && ep.sequence == 31);
    for (unsigned j = 0; j < 31; ++j) r.take(3, 8, b, uint8_t(j));
    assert(r.t.reap(3).count == 31);
    assert(send(r, wmi, b).count == 3520 && ep.credits == 31);
    r.take(3, 8, b, 31);
    auto reply = r.put(2, frame(8, b));
    assert(reply.state == Message::Payload && reply.service == wmi && reply.length == 3512);
    auto y = std::make_unique<Radio>();
    y->connect(1, 512);
    assert(send(*y, wmi, Bytes(505)).state == Transfer::Invalid);
    assert(y->t.protocol().ep[8].credits == 1 && !y->pipe(3).queue.ours);
    assert(send(*y, wmi, Bytes(504)).count == 512);
}

static void malformed() {
    auto bundled = frame(8, {3}, report(8, 1));
    bundled[1] |= 4;
    for (auto msg : {bundled, frame(0, {1}, report(8, 1)), frame(0, {1, 0, 0, 0}, report(8, 1)),
                     frame(8, {}, {1, 4, 0, 0, 8, 1, 0, 0, 1, 4, 0}), frame(8, {7}, report(1, 1)),
                     frame(8, {}, report(8, 2)), frame(8, {}, {1, 8, 0, 0, 8, 1, 0, 0, 8, 1, 0, 0}),
                     frame(8, {}, {1, 0, 0, 0}), frame(8, {}, {1, 3, 0, 0, 8, 1, 0}),
                     frame(8, {}, {1, 4, 0, 0, 8}), frame(8, {}, {3, 4, 0, 0, 8, 1, 0, 0}),
                     frame(8, {}, {1, 4}), frame(1, {1}), frame(2, {1}), frame(9, {1}),
                     frame(8, {}), Bytes{8, 4, 1, 0, 0, 0, 0, 0, 1}, Bytes{8, 2, 1, 0, 9, 0, 0, 0, 1},
                     Bytes{8, 0, 1, 0, 0, 0, 0, 0, 3, 4}}) {
        auto r = std::make_unique<Radio>();
        r->connect();
        assert(send(*r, wmi, {44}).state == Transfer::Done);
        bad(*r, 2, msg);
    }
}

static void direct() {
    auto w = Radio::standard;
    w.firmwareCaps = 2;
    auto x = std::make_unique<Radio>(w);
    auto &r = *x;
    assert(r.t.reap(0).state == Transfer::Invalid && r.t.receive(5).state == Message::Invalid);
    for (unsigned i = 0; i < 70; ++i) {
        const Bytes raw = i % 2 ? Bytes{14} : ready();
        const auto diag = r.put(7, raw);
        assert(diag.state == Message::Diagnostic && diag.service == 0x107);
        assert(diag.length == raw.size() && !std::memcmp(diag.data, raw.data(), raw.size()));
        assert(!r.t.protocol().rx && r.t.state() == Transport::AwaitReady);
    }
    r.connect();
    assert(r.t.protocol().ep[0].ulPipe == 4 && !r.pipe(0).queue.ours && r.pipe(4).queue.ours == 3);
    const Bytes data(248, 0xb5);
    for (unsigned i = 0; i < 270; ++i) {
        assert(send(r, htt, data).count == 256);
        r.take(4, 1, data, uint8_t(i));
        assert(r.t.reap(4).count == 1);
    }
    assert(send(r, wmi, {5, 6}).count == 10);
    r.take(3, 8, {5, 6}, 0, 1);
    const auto credit = frame(0, {}, report(8, 1));
    assert(r.put(7, credit).state == Message::Diagnostic && r.t.protocol().ep[8].credits == 3);
    assert(r.put(2, credit).state == Message::Credits && r.t.protocol().ep[8].credits == 4);
}

int main() {
    direct();
    handshake();
    exchange();
    pressure();
    malformed();
}
