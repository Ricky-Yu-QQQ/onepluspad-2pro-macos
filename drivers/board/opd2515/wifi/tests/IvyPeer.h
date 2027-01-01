// SPDX-License-Identifier: BSD-2-Clause-Patent
// Two genuine GLINK and Wi-Fi QRTR endpoints. Only the firmware behind the remote service is synthetic.
#pragma once
#include "IvyLink.h"
#include <cassert>
#include <cstring>
#include <vector>

namespace bench {
using namespace ivy::wlan;
constexpr Peer address{145, 0x5000, 0x4000};
constexpr uint32_t ctrl = QCOM_QRTR_PORT_CTRL;

struct Fifo {
    uint32_t head{}, tail{};
    uint8_t bytes[0x4000]{};
    QcomGlinkFifo view() { return {&head, &tail, bytes, sizeof bytes}; }

    void command(uint32_t value) {
        auto f = view();
        assert(qcom_glink_tx_avail(&f) >= 8);
        memcpy(bytes + head, &value, 4);
        memset(bytes + head + 4, 0, 4);
        head = (head + 8) % sizeof bytes;
    }
    void leave(uint32_t available) {
        auto f = view();
        while (qcom_glink_tx_avail(&f) > available) command(QCOM_GLINK_READ_NOTIF);
        assert(qcom_glink_tx_avail(&f) == available);
    }
};

struct Buses {
    Fifo tx, rx;
    QcomGlink ap{}, dsp{};
    Buses() {
        qcom_glink_init(&ap, tx.view(), rx.view(), nullptr, nullptr);
        qcom_glink_init(&dsp, rx.view(), tx.view(), nullptr, nullptr);
    }
};

struct Pair : Buses {
    Intents buffers{};
    Link link{ap, buffers, address.client};
    QcomGlinkChannel *remote;
    QcomQrtr router{};
    uint8_t inbox[2 * 8192]{};
    std::vector<uint8_t> request;
    unsigned count{}, confirms{}, largest{};
    bool confirm{};

    explicit Pair(bool offer = true, bool announce = true) {
        QcomGlinkClient cb{nullptr, wire};
        remote = qcom_glink_channel(&dsp, "IPCRTR", 8192, offer ? 2 : 0, inbox, &cb, this, 1);
        assert(remote);
        qcom_qrtr_init(&router, address.node, emit, this);
        if (announce) assert(!qcom_qrtr_add_service(&router, 0x45, 0x301, address.server, message, this));
    }

    void other() { assert(qcom_glink_poll(&dsp) >= 0); }
    void turn(unsigned n = 1) {
        while (n--) { link.poll(); other(); }
    }
    void open() {
        turn(10);
        Peer discovered{};
        assert(link.discover(discovered) && discovered.node == address.node &&
               discovered.client == address.client && discovered.server == address.server);
        assert(remote->up && router.hello_received && router.hello_sent);
        for (unsigned i = 0; i < QCOM_GLINK_MAX_REMOTE_INTENTS; ++i) {
            auto &slot = remote->remote[i];
            assert(bool(slot.valid) == (i < 10));
            if (i < 10) assert(slot.id == i + 1 && slot.size == (i < 5 ? 2048u : i < 8 ? 8192u : 17408u));
        }
        auto &ch = ap.channel[0];
        uint32_t end = 0;
        for (unsigned i = 0; i < 10; ++i) {
            assert(ch.local[i].data == buffers.slots + end);
            end += ch.local[i].size;
        }
        assert(ch.intent_count == 10 && ch.fixed_intent_count == 10 && end == sizeof buffers.slots);
    }

    void post(const uint8_t *p, uint32_t n, bool ack = false) {
        confirm = ack;
        assert(!qcom_qrtr_send_data(&router, address.server, 1, address.client, p, n));
        confirm = false;
    }
    void raw(const void *p, uint32_t n) { assert(!qcom_glink_send(&dsp, remote, p, n)); }
    void control(uint32_t type, uint32_t port = address.server, uint32_t svc = 0x45, uint32_t instance = 0x301) {
        const uint32_t ad[] = {1, type, address.node, ctrl, 0, 20, 1, ctrl, type, svc, instance, address.node, port};
        raw(ad, sizeof ad);
    }
    static int emit(void *ctx, const uint8_t *p, uint32_t n) {
        auto &b = *static_cast<Pair *>(ctx);
        std::vector<uint8_t> packet(p, p + n);
        if (b.confirm) packet[16] = 1;
        return qcom_glink_send(&b.dsp, b.remote, packet.data(), n);
    }
    static void wire(void *ctx, QcomGlinkChannel *, const uint8_t *p, uint32_t n) {
        auto &b = *static_cast<Pair *>(ctx);
        uint32_t words[8];
        assert(n >= sizeof words);
        memcpy(words, p, sizeof words);
        assert(words[0] == 1 && words[2] == 1 && words[5] && n == 32 + ((words[5] + 3) & ~3u));
        if (words[1] == 1 || words[1] == 7) {
            assert(words[3] == address.client && words[6] == address.node && words[7] == address.server);
            for (uint32_t i = 32 + words[5]; i < n; ++i) assert(!p[i]);
            if (n > b.largest) b.largest = n;
            if (words[1] == 7) {
                const uint32_t resume[] = {7, 1, address.client, 0, 0};
                assert(n == 52 && !memcmp(p + 32, resume, sizeof resume));
                b.confirms++;
            }
        }
        assert(!qcom_qrtr_receive(&b.router, p, n));
    }
    static void message(void *ctx, QcomQrtr *, uint32_t port, uint32_t src, uint32_t from, const uint8_t *p, uint32_t n) {
        auto &b = *static_cast<Pair *>(ctx);
        assert(port == address.server && src == 1 && from == address.client);
        assert(n >= 7 && p[0] == 0 && p[1] + 256u * p[2] == ++b.count);
        b.request.assign(p, p + n);
    }
};

}  // namespace bench
