// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic FAT files and real QRTR decoding. The volume test exercises the actual FAT name and directory reader.
#include "IvySession.h"
#include "IvyFrames.h"
#include <memory>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <initializer_list>

using namespace ivy::wlan;
using namespace sm8750wifi;
using Step = Session::Step;
static constexpr Peer peer{21, 0x628, 0x4000};
static Storage ram;
static unsigned fail;
static bool haveRegdb, haveTrace;

int fat_open(FatVolume *, const char *path, FatFile *out) {
    if (!strcmp(path, "image/wcn7750/bdwlan.e01")) *out = {1, 125420, 0};
    else if (haveRegdb && !strcmp(path, "image/wcn7750/regdb.bin")) *out = {2, 24278, 0};
    else if (!strcmp(path, "image/wcn7750/phy_ucode.elf")) *out = {3, 283276, 0};
    else if (!strcmp(path, "image/wcn7750/aux_ucode.elf")) *out = {4, 53672, 0};
    else if (haveTrace && !strcmp(path, "image/wcn7750/qdss_trace_config_perf_v1.cfg")) *out = {5, 4702, 0};
    else return FatNotFound;
    return 0;
}

int fat_read(FatVolume *, const FatFile *f, uint64_t at, void *to, size_t n) {
    assert(at <= f->size && n <= f->size - at);
    if (fail == f->first_cluster) return FatReadError;
    memset(to, f->first_cluster, n);
    return 0;
}

struct Trial {
    FatVolume volume{};
    Session s;
    QcomQrtr router{};
    uint8_t buf[256]{};
    QmiWriter w;
    uint16_t tx = 0, req = 0;
    bool aux = true, mandatory = false;
    uint64_t extraCaps = 0;

    Trial(uint64_t p = iova, uint64_t a = ipa - sizeof ram.aux)
        : s(peer, Host(0, nullptr), volume, ram, p, a) {
        fail = 0;
        haveTrace = haveRegdb = true;
        qcom_qrtr_init(&router, 1, [](void *, const uint8_t *, uint32_t) { return 0; }, nullptr);
        auto in = [](void *ctx, QcomQrtr *, uint32_t local, uint32_t node, uint32_t port, const uint8_t *m, uint32_t n) {
            static_cast<Session *>(ctx)->receive({node, port, local}, m, n);
        };
        assert(!qcom_qrtr_add_client(&router, peer.client, in, &s));
        control(QCOM_QRTR_HELLO);
        control(QCOM_QRTR_NEW_SERVER);
        assert(!qcom_qrtr_find_service(&router, 0x45, 0x301, nullptr, nullptr));
    }

    void control(uint32_t kind) {
        const uint32_t ctl = QCOM_QRTR_PORT_CTRL;
        uint32_t frame[] = {1, kind, peer.node, ctl, 0, 20, 1, ctl, kind, 0x45, 0x301, peer.node, peer.server};
        assert(!qcom_qrtr_receive(&router, reinterpret_cast<uint8_t *>(frame), sizeof frame));
        if (kind == QCOM_QRTR_BYE || kind == QCOM_QRTR_DEL_SERVER) {
            assert(qcom_qrtr_find_service(&router, 0x45, 0x301, nullptr, nullptr));
            s.cancel();
        }
    }

    void send() {
        assert(s.next() && s.waiting() && !s.next());
        const auto *d = ram.packet + QCOM_QRTR_HEADER;
        assert((d[1] | (d[2] << 8)) == ++tx);
        req = d[3] | (d[4] << 8);
    }
    void result(bool ok = true) {
        qmiBegin(w, buf, sizeof buf, 2, tx, req);
        qmiU32(w, 2, ok ? 0 : 0x005e0001);
    }
    void post(Peer source = peer, unsigned shorter = 0) {
        QcomQrtr remote{};
        auto deliver = [](void *ctx, const uint8_t *frame, uint32_t bytes) {
            return qcom_qrtr_receive(static_cast<QcomQrtr *>(ctx), frame, bytes);
        };
        qcom_qrtr_init(&remote, source.node, deliver, &router);
        const auto n = qmiEnd(w);
        assert(n >= 7 && !qcom_qrtr_send_data(&remote, source.server, 1, source.client, buf, n - shorter));
    }
    void event(uint16_t id, Peer source = peer) {
        qmiBegin(w, buf, sizeof buf, 4, 0, id);
        post(source);
    }
    void reply(bool ok = true) {
        result(ok);
        if (ok && req == 0x24) {
            qmiU32(w, 0x11, 1);
            if (aux || extraCaps) qmiU64(w, 0x1a, extraCaps | (aux ? 4 : 0));
            if (mandatory) qmiU8(w, 0x23, 1);
        }
        if (ok && req == 0x4c) {
            qmiU64(w, 0x10, 0x100000000ull);
            qmiU32(w, 0x11, 0x200000);
        }
        post();
    }
    void run(Step target) {
        while (s.step() != target) {
            assert(tx < 40);
            send();
            reply();
        }
    }
    void stop() { assert(s.step() == Step::Stopped && !s.waiting() && !s.next()); }
};

static void complete() {
    int order[] = {0, 1, 2};
    do {
        for (int opt = 0; opt < 8; ++opt) {
            Trial x;
            haveRegdb = opt & 1;
            haveTrace = opt & 2;
            x.aux = opt & 4;
            x.mandatory = haveRegdb;
            x.event(0x38);
            x.event(0x21);
            x.event(0x3e);
            x.run(Step::WaitInit);
            assert(x.tx == 26 + 4 * haveRegdb + haveTrace + x.aux);
            assert(!x.s.next() && !x.s.waiting());
            x.event(0x21);
            x.event(0x38, {22, peer.server, peer.client});
            assert(x.s.step() == Step::WaitInit);
            x.event(0x38);
            assert(x.s.step() == Step::Calibrate);
            x.send();
            assert(x.req == 0x22);
            for (int op : order) {
                assert(x.s.step() != Step::Complete);
                if (!op) x.reply();
                else x.event(op == 1 ? 0x21 : 0x3e);
            }
            assert(x.s.step() == Step::Complete && !x.s.next());
            for (auto b : ram.phy) assert(b == 3);
            if (x.aux) for (auto b : ram.aux) assert(b == 4);
        }
    } while (std::next_permutation(order, order + 3));
}

static void lifecycle() {
    Trial x;
    x.send();
    x.result();
    x.post({peer.node + 1, peer.server, peer.client});
    x.post({peer.node, peer.server + 1, peer.client});
    x.post({peer.node, peer.server, peer.client + 1});
    x.s.receive({peer.node, peer.server, peer.client + 1}, x.buf, qmiEnd(x.w));
    x.buf[1]++;
    x.post();
    x.buf[1]--;
    x.buf[3]++;
    x.post();
    assert(x.s.waiting() && x.s.step() == Step::Register);
    x.reply();
    x.post();
    assert(x.s.step() == Step::HostCap && !x.s.waiting());
    x.run(Step::Regdb);
    x.send();
    x.reply();
    assert(x.s.step() == Step::Regdb);
    x.send();
    x.reply(false);
    assert(x.s.step() == Step::Board);
    x.run(Step::Aux);
    x.send();
    x.event(0x38);
    x.reply();
    assert(x.s.step() == Step::Trace);
    x.send();
    x.reply(false);
    assert(x.s.step() == Step::Calibrate);
    x.send();
    x.event(0x3e);
    x.event(0x21);
    x.reply(false);
    x.stop();
    for (auto kind : {QCOM_QRTR_BYE, QCOM_QRTR_DEL_SERVER}) {
        Trial stale;
        stale.run(Step::Board);
        stale.send();
        stale.control(kind);
        stale.reply();
        stale.event(0x38);
        stale.stop();
    }
}

static void packets() {
    // Optional extensions are accepted. Replaying a previous transaction of the same type cannot consume another part.
    Trial x;
    x.send();
    x.result();
    qmiU32(x.w, 0xfe, 1);
    x.post();
    x.run(Step::Board);
    x.send();
    // DRIVER_ASYNC_DATA and QDSS_TRACE_REQ_MEM have unrelated mandatory fields. Neither completes a request.
    uint8_t async[] = {4, 0, 0, 0x61, 0, 11, 0, 1, 3, 0, 1, 0, 0xa5, 2, 2, 0, 3, 0};
    uint8_t trace[] = {4, 0, 0, 0x3f, 0, 4, 0, 1, 1, 0, 0};
    x.s.receive(peer, async, sizeof async);
    x.s.receive(peer, trace, sizeof trace);
    assert(x.s.waiting() && x.s.step() == Step::Board);
    x.reply();
    x.send();
    x.post();
    assert(x.s.waiting() && x.s.step() == Step::Board);
    x.reply();
    x.run(Step::WaitInit);
    x.event(0x38);
    x.send();
    x.reply();
    x.event(0x21);
    x.event(0x21);
    x.event(0x3e, {peer.node, peer.server + 1, peer.client});
    assert(x.s.step() == Step::WaitDone);
    x.event(0x3e);
    assert(x.s.step() == Step::Complete);
    Trial first;
    first.aux = haveTrace = false;
    first.run(Step::Phy);
    first.event(0x38);
    first.send();
    first.reply();
    assert(first.s.step() == Step::WaitInit);  // prior to the last request is too early
    for (unsigned tag : {0x10, 0x11, 0x12}) {
        Trial bad;
        bad.run(Step::WaitInit);
        qmiBegin(bad.w, bad.buf, sizeof bad.buf, 4, 0, 0x38);
        qmiU8(bad.w, tag, 0);
        bad.post();
        bad.stop();
    }
    Trial early;
    early.aux = haveTrace = false;
    early.run(Step::Phy);
    early.send();
    early.event(0x38);
    early.reply();
    assert(early.s.step() == Step::Calibrate);
    // An incomplete optional header must not read even one byte beyond the declared message.
    for (uint8_t payload : {7, 8}) {
        Trial shortTag;
        shortTag.send();
        uint8_t raw[] = {2, 1, 0, 0x20, 0, payload, 0, 2, 4, 0, 0, 0, 0, 0, 0xfd};
        shortTag.s.receive(peer, raw, sizeof raw);
        shortTag.stop();
    }
    Trial missing;
    missing.send();
    missing.s.receive(peer, nullptr, 0);
    missing.stop();
    for (unsigned count : {1, 5, 6, 15}) {
        Trial torn;
        torn.send();
        torn.result();
        torn.s.receive(peer, torn.buf, count);
        torn.stop();
    }
}

static void errors() {
    for (Step t : {Step::Register, Step::HostCap, Step::Capability, Step::Device, Step::Regdb,
                   Step::Board, Step::Phy, Step::Aux}) {
        Trial x;
        x.mandatory = true;
        x.run(t);
        x.send();
        x.reply(false);
        x.stop();
    }
    for (Step optional : {Step::Regdb, Step::Trace}) {
        Trial x;
        x.run(optional);
        x.send();
        x.result(false);
        x.buf[10] = 2;  // undefined result
        x.post();
        x.stop();
    }
    for (int fault = 0; fault < 9; ++fault) {
        Trial x;
        x.send();
        x.result();
        switch (fault) {
        case 0: qmiU32(x.w, 2, 0); break;
        case 1: qmiU8(x.w, 1, 0); break;
        case 2: qmiU64(x.w, 0x10, 1); break;
        case 3: qmiU32(x.w, 0x10, 0); break;
        case 4: x.w.length = 7; break;
        case 5: ++x.w.length; break;
        case 6: ++x.buf[8]; break;
        case 7: --x.w.length; break;
        case 8: break;
        }
        x.post(peer, fault == 8);
        x.stop();
    }
    for (int fault = 0; fault < 6; ++fault) {
        Trial x;
        x.run(Step::Capability);
        x.send();
        x.result();
        if (fault != 0) qmiU32(x.w, 0x11, fault == 1 ? 0x101 : 1);
        if (fault == 2) qmiU32(x.w, 0x1a, 4);
        if (fault == 3) qmiU32(x.w, 0x23, 1);
        if (fault == 4) qmiU8(x.w, 0x23, 2);
        if (fault == 5) { haveRegdb = false; qmiU8(x.w, 0x23, 1); }
        x.post();
        x.stop();
    }
    for (uint64_t bar : {0ull, 1ull, ~0ull}) {
        Trial x;
        x.run(Step::Device);
        x.send();
        x.result();
        qmiU64(x.w, 0x10, bar);
        qmiU32(x.w, 0x11, bar == 1 ? 0x1fffff : 0x200000);
        x.post();
        x.stop();
    }
    for (auto event : {0x38, 0x21, 0x3e}) {
        Trial x;
        x.run(Step::WaitInit);
        if (event != 0x38) { x.event(0x38); x.send(); }
        qmiBegin(x.w, x.buf, sizeof x.buf, 4, 0, event);
        qmiU8(x.w, event == 0x21 ? 2 : 0x10, 0);
        x.post();
        x.stop();
    }
    for (uint64_t p : {iova - 1, ipa - sizeof ram.phy + 1, UINT64_MAX, iova + 1}) {
        Trial x(p, iova);
        x.run(Step::Capability);
        x.send();
        x.reply();
        x.stop();
    }
    for (uint64_t a : {iova - 1, ipa - sizeof ram.aux + 1, UINT64_MAX, iova + sizeof ram.phy - 1}) {
        Trial x(iova, a);
        x.run(Step::Capability);
        x.send();
        x.reply();
        x.stop();
    }
    // Isolate each lower bound from the overlap check.
    Trial below(iova - 1, ipa - sizeof ram.aux);
    below.run(Step::Capability);
    below.send();
    below.reply();
    below.stop();
    Trial belowAux(ipa - sizeof ram.phy, iova - 1);
    belowAux.run(Step::Capability);
    belowAux.send();
    belowAux.reply();
    belowAux.stop();
    Trial adjacent(iova, iova + sizeof ram.phy);
    adjacent.run(Step::Device);
    unsigned file = 0;
    for (Step t : {Step::Board, Step::Regdb, Step::Phy, Step::Aux, Step::Trace}) {
        Trial x;
        x.run(t);
        fail = ++file;
        assert(!x.s.next());
        x.stop();
    }
}

static void handoff() {
    for (unsigned bits : {0u, 2u, 4u, 6u}) {
        constexpr uint64_t phy = 0xb1000000, aux = 0xb1046000;
        Trial x(phy, aux);
        x.aux = bits & 4;
        x.extraCaps = (uint64_t(1) << 40) | (bits & 2);
        auto windows = test::Radio::standard;
        windows.phy = 0;
        x.run(Step::WaitInit);
        assert(!x.s.handoff(windows) && !windows.phy);
        x.event(0x38);
        x.send();
        x.reply();
        x.event(0x3e);
        assert(!x.s.handoff(windows));
        x.event(0x21);
        assert(x.s.handoff(windows) && windows.firmwareCaps == ((uint64_t(1) << 40) | bits));
        assert(windows.phy == phy && windows.aux == (x.aux ? aux : 0));
        auto r = std::make_unique<test::Radio>(windows);
        assert(r->put(2, test::ready()).state == Message::Advanced);
        r->take(bits & 2 ? 4 : 0, 0, {2, 0, 0, 3, 8, 0, 0, 0}, 0);
        x.s.cancel();
        assert(!x.s.handoff(windows));
    }
}

int main() {
    handoff();
    complete();
    lifecycle();
    errors();
    packets();
}
