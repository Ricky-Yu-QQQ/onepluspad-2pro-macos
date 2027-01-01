// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IvyPeer.h"
#include "IvyFrames.h"
#include <memory>

using namespace bench;
using namespace sm8750wifi;
using Step = Session::Step;
static FatVolume volume{};
static Storage scratch;
static unsigned reads;

int fat_open(FatVolume *, const char *path, FatFile *out) {
    if (!strcmp(path, "image/wcn7750/bdwlan.e01")) *out = {1, 125420, 0};
    else if (!strcmp(path, "image/wcn7750/phy_ucode.elf")) *out = {2, 283276, 0};
    else if (!strcmp(path, "image/wcn7750/aux_ucode.elf")) *out = {3, 53672, 0};
    else if (!strcmp(path, "image/wcn7750/qdss_trace_config_perf_v1.cfg")) *out = {4, 4702, 0};
    else return FatNotFound;
    return 0;
}
int fat_read(FatVolume *, const FatFile *file, uint64_t at, void *to, size_t n) {
    assert(at + n <= file->size);
    memset(to, ++reads, n);
    return 0;
}

struct Run : Pair {
    Session s;
    bool aux = true, direct = false;
    uint64_t extra = 0;
    explicit Run(const int *temp = nullptr)
        : s(address, Host(0, temp), volume, scratch, iova, iova + 0x80000) {
        assert(!link.attach(s));
        open();
        assert(link.attach(s) && !link.attach(s));
    }
    void event(uint8_t id, bool confirmed = false) {
        const uint8_t msg[7] = {4, 0, 0, id};
        post(msg, sizeof msg, confirmed);
    }
    void result(uint16_t tx, uint16_t id, uint16_t status = 0) {
        uint8_t bytes[256];
        QmiWriter w;
        qmiBegin(w, bytes, sizeof bytes, 2, tx, id);
        qmiU32(w, 2, status);
        if (id == 0x24) {
            qmiU32(w, 0x11, 1);
            if (aux || direct || extra) qmiU64(w, 0x1a, extra | (aux ? 4 : 0) | (direct ? 2 : 0));
        }
        if (id == 0x4c) {
            qmiU64(w, 0x10, 0x100000000ull);
            qmiU32(w, 0x11, 0x200000);
        }
        post(bytes, qmiEnd(w));
    }
    void reply() {
        assert(s.waiting() && request.size() >= 7);
        result(count, request[3] + 256u * request[4]);
    }
    void reach(Step target) {
        turn();
        for (unsigned i = 0; i < 35 && s.step() != target; ++i) { reply(); turn(); }
        assert(s.step() == target && !link.failed());
    }
    void stopped() {
        turn();
        assert(link.failed() && !link.drained() && s.step() == Step::Stopped && !s.waiting());
        Peer p;
        assert(!link.discover(p));
    }
};

static void flow() {
    Run b;
    b.reach(Step::Device);
    b.reply();
    // Block the first large BDF send, then present a reply before the peer has seen the request.
    b.tx.leave(0);
    const auto before = reads;
    b.link.poll();
    assert(b.s.step() == Step::Board && b.s.waiting() && reads == before + 1);
    assert(b.count == 4 && b.ap.tx_blocked);
    b.result(5, 0x25);
    b.link.poll();
    b.other();
    assert(b.count == 4 && b.s.step() == Step::Board && reads == before + 1);
    b.turn();
    assert(b.count == 5 && reads == before + 1 && b.largest == 6224 && b.request.size() == 6189);
    b.reach(Step::Aux);
    b.reply();
    b.tx.leave(0);
    b.link.poll();
    assert(b.s.step() == Step::Trace);
    // An INIT for the completed AUX handoff is valid while the optional trace request is stalled.
    b.event(0x38);
    b.result(b.count + 1, 0x44);
    b.link.poll();
    assert(b.s.step() == Step::Trace);
    b.other();
    b.turn();
    b.reply();
    b.tx.leave(0);
    b.link.poll();
    assert(b.s.step() == Step::Calibrate);
    b.event(0x21);
    b.event(0x3e);
    b.link.poll();
    b.other();
    b.turn();
    b.reply();
    b.turn(2);
    assert(b.s.step() == Step::WaitDone);
    b.event(0x21);
    b.turn();
    b.event(0x3e, true);
    b.tx.leave(0);
    b.link.poll();
    assert(b.s.step() == Step::Complete && b.ap.done_deferred && !b.link.drained());
    b.other();
    assert(!b.link.drained() && !b.confirms);
    b.link.poll();
    assert(!b.link.drained());
    b.other();
    assert(b.confirms == 1 && b.ap.done_retried && !b.link.drained());
    b.turn(3);
    assert(b.link.drained() && b.confirms == 1);
}

static void blockedInit(bool aux) {
    Run b;
    b.aux = aux;
    b.reach(aux ? Step::Phy : Step::Board);
    if (!aux) for (unsigned i = 1; i < 21; ++i) { b.reply(); b.turn(); }
    b.reply();
    b.tx.leave(0);
    b.link.poll();
    assert(b.s.step() == (aux ? Step::Aux : Step::Phy));
    b.event(0x38);
    b.link.poll();
    b.other();
    b.turn();
    b.reply();
    b.turn();
    assert(b.s.step() == Step::Trace);
    b.reply();
    b.turn();
    assert(b.s.step() == Step::WaitInit);
}

static void discovery() {
    Peer p;
    Pair delayed(false);
    delayed.turn(8);
    assert(delayed.remote->up && !delayed.router.hello_received && delayed.ap.intents.requests_tx);
    qcom_qrtr_start(&delayed.router);
    delayed.control(4);
    delayed.turn(2);
    assert(!delayed.link.failed() && !delayed.link.discover(p));
    // Give the remote one fixed credit after the failed intent request.
    auto &ch = *delayed.remote;
    ch.intent_count = ch.fixed_intent_count = 1;
    ch.local[0].size = 8192;
    ch.local[0].data = delayed.inbox;
    delayed.turn(5);
    assert(delayed.link.discover(p) && delayed.router.hello_received);

    Pair early(true, false);
    auto &local = early.ap.channel[0];
    for (unsigned i = 0; i < 6 && local.open_sent != 1; ++i) early.turn();
    assert(!local.open_acked && early.remote->up);
    early.tx.leave(32);
    early.turn();
    assert(!local.up && early.remote->remote[1].valid && !early.remote->remote[2].valid);
    qcom_qrtr_start(&early.router);
    early.control(4);
    early.tx.leave(0);
    early.link.poll();
    assert(!local.up && early.ap.rx_data == 2 && !early.link.discover(p));
    early.other();
    early.turn(5);
    assert(early.link.discover(p) && early.router.hello_received);
    for (Peer wrong : {Peer{13, p.server, p.client}, Peer{p.node, 4, p.client}, Peer{p.node, p.server, 3}}) {
        Session s(wrong, Host(0, nullptr), volume, scratch, iova, ipa);
        assert(!early.link.attach(s));
    }
    Session used(p, Host(0, nullptr), volume, scratch, iova, ipa);
    assert(used.next() && !early.link.attach(used));
}

// IPCRTR counts option bytes. The complete packet must still be word aligned.
static void compact() {
    Run b;
    b.turn();
    uint8_t good[] = {3, 1, 1, 4, 14, 0, 0, 0, 145, 0, 0, 0x50, 1, 0, 0, 0x40, 1, 2, 3, 4,
                      2, 1, 0, 0x20, 0, 7, 0, 2, 4, 0, 0, 0, 0, 0, 0, 0};
    for (auto at : {8, 10, 12, 14}) {
        good[at]++;
        b.raw(good, sizeof good);
        good[at]--;
        b.turn();
        assert(!b.confirms && b.count == 1 && b.s.waiting());
    }
    Run unaligned;
    unaligned.turn();
    std::vector<uint8_t> odd(good, good + sizeof good);
    odd.erase(odd.begin() + 19);
    odd[3] = 3;
    unaligned.raw(odd.data(), odd.size());
    unaligned.stopped();
    b.raw(good, sizeof good);
    b.turn(2);
    assert(b.s.step() == Step::HostCap && b.count == 2 && b.confirms == 1);
    Pair fresh(true, false);
    fresh.turn(8);
    Peer p;
    assert(!fresh.link.discover(p));
    uint8_t ad[] = {3, 4, 0, 0, 20, 0, 0, 0, 145, 0, 0xfe, 0xff, 1, 0, 0xff, 0xff,
                    4, 0, 0, 0, 0x45, 0, 0, 0, 1, 3, 0, 0, 145, 0, 0, 0, 0, 0x50, 0, 0};
    for (auto at : {8, 10, 12, 14, 16 + 4, 16 + 8, 16 + 12}) {
        ad[at] ^= 4;
        fresh.raw(ad, sizeof ad);
        ad[at] ^= 4;
        fresh.turn();
        assert(!fresh.link.discover(p) && !fresh.link.failed());
    }
    fresh.raw(ad, sizeof ad);
    fresh.turn();
    assert(fresh.link.discover(p) && p.server == address.server);
    ad[1] = ad[16] = 5;
    ad[14] = 0xfe;
    fresh.raw(ad, sizeof ad);
    fresh.turn();
    assert(fresh.link.failed());
}

static void lost() {
    for (unsigned which = 0; which < 11; ++which) {
        Run b;
        b.turn();
        b.control(4);  // Same-port duplicate leaves the binding intact.
        b.turn();
        assert(!b.link.failed());
        switch (which) {
        case 0: b.control(5); b.control(4); b.reply(); break;
        case 1: b.control(3); b.control(2); b.control(4); break;
        case 2: b.control(4, address.server + 1); break;
        case 3: b.control(4, address.server, 0x42); break;
        case 4: b.control(4, address.server, 0x45, 0x101); break;
        case 5: b.rx.command(QCOM_GLINK_CLOSE | (b.remote->lcid << 16)); break;
        case 6: b.rx.command(0xabcd); break;
        case 7: qcom_glink_disconnect(&b.ap); break;
        case 8: b.link.stop(); break;
        case 9: b.ap.tx.length = 1024; b.reply(); break;  // HOST_CAP does fit, a subsequent BDF does not
        case 10: b.ap.tx.length = 128; b.reply(); break;
        }
        if (which == 9) {
            b.turn(); b.reply(); b.turn(); b.reply(); b.turn(); b.reply();
        }
        b.stopped();
    }
}

static void invalid() {
    for (int fault = 0; fault < 10; ++fault) {
        Run b;
        uint32_t ad[] = {1, 4, address.node, ctrl, 0, 20, 1, ctrl, 4, 0x45, 0x301, address.node, address.server};
        uint32_t n = sizeof ad;
        switch (fault) {
        case 0: n = 31; break;
        case 1: n -= 1; break;
        case 2: ad[5] = 0; n = 32; break;
        case 3: ad[5] = 4; break;
        case 4: ad[5] = 16; n = 48; break;
        case 5: ad[5] = 0xffffffff; break;
        case 6: ad[8] = 5; break;
        case 7: ad[12] = ctrl; break;
        case 8: ad[0] = 0xff000103; break;
        case 9: ad[0] = 3; n = 15; break;
        }
        b.raw(ad, n);
        b.stopped();
    }
    for (int match : {0, 1}) {
        Pair b(true, false);
        b.turn(8);
        Peer p;
        for (unsigned i = 0; i < 63; ++i) {
            b.control(4, 0x100 + i, 0x42);
            b.turn();
        }
        assert(!b.link.discover(p) && !b.link.failed());
        b.control(4);
        b.control(4);
        b.turn();
        assert(b.link.discover(p));
        b.control(4, 0x900, match ? 0x45 : 0x41);
        b.turn();
        assert(b.link.failed());
    }
}

static void detach() {
    Pair b;
    b.open();
    {
        Session temporary(address, Host(0, nullptr), volume, scratch, iova, ipa);
        assert(b.link.attach(temporary));
        b.turn();
        b.link.stop();
        assert(temporary.step() == Step::Stopped);
    }
    b.link.stop();
    qcom_glink_disconnect(&b.ap);
    assert(b.link.failed());
}

static void standalone() {
    QcomQrtr q{};
    qcom_qrtr_init(&q, 1, [](void *, const uint8_t *, uint32_t) { return 0; }, nullptr);
    uint32_t ad[] = {1, 4, 145, ctrl, 0, 20, 1, ctrl, 4, 0x45, 0x301, 145, 0x5000};
    auto deliver = [&](unsigned len) {
        return qcom_qrtr_receive_ipcrtr(&q, reinterpret_cast<uint8_t *>(ad), len, 0x4000, 0);
    };
    assert(!deliver(52) && !q.remote_count);
    ad[1] = ad[8] = 2;
    assert(!deliver(52) && q.hello_received);
    ad[1] = ad[8] = 4;
    ad[5] = 16;
    assert(deliver(48) && !q.remote_count);
    ad[5] = 20;
    for (uint32_t reserved : {0u, 0xfffeu, 0xffffu, 0xfffffffeu, 0xffffffffu}) {
        ad[12] = reserved;
        assert(deliver(52) && !q.remote_count);
        assert(qcom_qrtr_receive_ipcrtr(&q, reinterpret_cast<uint8_t *>(ad), 52, reserved, 0));
        Buses bus;
        Intents mem{};
        Link invalid(bus.ap, mem, reserved);
        assert(invalid.failed());
    }
    ad[1] = 1;
    ad[5] = 0;
    assert(deliver(32));
    ad[5] = 3;
    assert(deliver(35) && deliver(40) && !deliver(36));
    Pair close(false, false);
    close.turn(6);
    assert(close.remote->up);
    close.rx.command(QCOM_GLINK_CLOSE | (close.remote->lcid << 16));
    close.turn();
    assert(close.link.failed());
    Pair bye(true, false);
    bye.turn(6);
    bye.control(3);
    bye.turn();
    assert(bye.link.failed());
    Pair conflict(true, false);
    conflict.turn(6);
    conflict.control(4, 0x3000, 0x44);
    conflict.control(4);
    conflict.turn();
    assert(!conflict.link.failed());
    conflict.control(4, 0x3000);
    conflict.turn();
    assert(conflict.link.failed());
}

static void deferred() {
    Run b;
    assert(!b.link.drained());
    b.reach(Step::Trace);
    b.event(0x38);
    b.reply();
    b.turn();
    b.reply();
    b.event(0x21);
    b.turn(3);
    assert(b.s.step() == Step::WaitDone && !b.link.drained());
    // Both peer credits have retired and a fresh offer was already requested. A deferred confirmation
    // alone keeps this exchange open, even after all the bytes in both FIFOs have been consumed.
    auto &ch = b.ap.channel[0];
    ch.remote[0].valid = ch.remote[1].valid = 0;
    ch.intent_asked = 1;
    b.event(0x3e, true);
    b.turn(2);
    assert(b.s.step() == Step::Complete && !b.link.drained() && !b.confirms);
    ch.remote[0].valid = ch.remote[1].valid = 1;
    ch.intent_asked = 0;
    b.turn(3);
    assert(b.link.drained() && b.confirms == 1);
    ch.remote[0].busy = 1;
    assert(!b.link.drained());
    ch.remote[0].busy = 0;
    ch.local[0].done_due = 1;
    assert(!b.link.drained());
    ch.local[0].done_due = 0;
    b.tx.command(QCOM_GLINK_READ_NOTIF);
    assert(!b.link.drained());
    b.other();
    b.rx.command(QCOM_GLINK_READ_NOTIF);
    assert(!b.link.drained());
    b.turn();
    assert(b.link.drained());
}

// Reach the explicit enable boundary with the same CE allocation used later by the HTC peer.
static void mission(unsigned bits, const int *boot, const int *probe, bool delayed, unsigned fault = 0) {
    Run b(boot);
    b.aux = bits & 4;
    b.direct = bits & 2;
    if (boot) b.extra = uint64_t(1) << 40;
    auto windows = test::Radio::standard;
    b.reach(Step::WaitInit);
    b.event(0x38);
    b.turn();
    const unsigned calibration = b.count;
    b.reply();
    b.event(0x3e);
    b.turn();
    b.event(0x21, true);
    b.tx.leave(0);
    b.link.poll();
    assert(b.s.step() == Step::Complete && !b.link.drained() && b.s.handoff(windows));
    assert(windows.firmwareCaps == (bits | b.extra));
    auto radio = std::make_unique<test::Radio>(windows);
    const auto &mem = radio->queues.layout();
    assert(mem.bytesUsed() && !b.link.beginEnable(mem, "ivy", probe));
    b.other();
    b.turn(5);
    assert(b.link.drained() && !b.link.beginEnable(mem, "", probe));
    if (!bits && !fault) {
        for (unsigned bad : {0, 1, 2, 3}) {
            auto w = windows;
            if (!bad) w.phy += 0x100000;
            if (bad == 1) w.firmwareCaps ^= uint64_t(1) << 40;
            if (bad == 2) w.ce = w.phy;
            if (bad == 3) { w.firmwareCaps = 4; w.aux = iova + 0x80000; }
            auto mismatch = std::make_unique<test::Radio>(w);
            const auto &wrong = mismatch->queues.layout();
            assert(bool(wrong.bytesUsed()) == (bad != 2) && !b.link.beginEnable(wrong, "ivy", probe));
        }
    }
    if (bits == 4 && !fault) {
        auto w = windows;
        w.aux += 0x100000;
        auto other = std::make_unique<test::Radio>(w);
        assert(other->queues.layout().bytesUsed() && !b.link.beginEnable(other->queues.layout(), "ivy", probe));
    }
    char name[] = "ivy";
    assert(b.link.beginEnable(mem, name, probe));
    name[0] = 'X';
    assert(!b.s.waiting() && b.s.step() == Step::Configure && !b.s.handoff(windows));
    assert(!b.link.drained() && !b.link.beginEnable(mem, name, probe));
    b.result(calibration + 1, 0x23); // no request sent
    b.tx.leave(0);
    b.link.poll();
    assert(b.count == calibration && b.s.waiting() && b.s.step() == Step::Configure);
    b.result(calibration + 1, 0x23); // blocked in GLINK
    b.link.poll();
    b.other();
    b.turn();
    assert(b.count == calibration + 1 && b.s.waiting() && b.s.step() == Step::Configure);
    assert(b.request.size() == (b.direct ? 573u : 541u) && b.request[3] == 0x23);
    assert(!memcmp(b.request.data() + 10, "ivy", 3) && b.request[b.request.size() - (b.direct ? 153 : 145)] == (b.direct ? 38 : 36));
    if (fault == 1) { b.result(b.count, 0x23, 1); b.stopped(); return; }
    if (fault == 2) { b.control(5); b.stopped(); return; }
    b.reply();
    b.turn();
    assert(b.count == calibration + 2 && b.s.step() == Step::Enable && b.s.waiting());
    assert(b.request.size() == (delayed ? 25u : 18u) && b.request[3] == 0x22);
    QmiMessage msg;
    uint32_t mode, delay;
    uint8_t debug;
    assert(qmiParse(b.request.data(), b.request.size(), msg));
    assert(qmiReadU32(msg, 1, &mode) && !mode && qmiReadU8(msg, 0x10, &debug) && !debug);
    assert(qmiReadU32(msg, 0x12, &delay) == delayed && (!delayed || delay == 500));
    b.result(calibration, 0x22);
    b.result(b.count, 0x23);
    b.turn(2);
    assert(b.s.step() == Step::Enable && b.s.waiting());
    if (fault == 3) { b.result(b.count, 0x22, 1); b.stopped(); return; }
    if (fault == 4) { b.control(5); b.stopped(); return; }
    b.reply();
    b.turn(3);
    assert(b.s.step() == Step::Mission && !b.s.waiting() && b.link.drained());
    assert(!b.link.beginEnable(mem, name, probe) && !b.s.handoff(windows));
    radio->connect();
    b.control(5);
    b.stopped();
}

int main() {
    const int warm = 5000, cold = 4999;
    for (unsigned bits : {0, 2, 4, 6}) {
        mission(bits, nullptr, nullptr, false);
        mission(bits, &warm, &warm, false);
        mission(bits, &cold, &warm, true);
        mission(bits, &warm, &cold, true);
    }
    for (unsigned fault : {1, 2, 3, 4}) mission(6, nullptr, nullptr, false, fault);
    detach();
    standalone();
    deferred();
    flow();
    blockedInit(true);
    blockedInit(false);
    discovery();
    compact();
    lost();
    invalid();
}
