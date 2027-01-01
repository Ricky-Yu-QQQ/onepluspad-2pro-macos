// SPDX-License-Identifier: BSD-2-Clause-Patent
// One in-memory WPSS link, polled by one non-reentrant owner. No doorbells, hardware or live file reads.
#pragma once
#include "IvySession.h"
#include "QcomGlink.h"

namespace ivy::wlan {

// alor.dtsi:1617–1638. Remote SMEM PID 13 selects the edge, not the QRTR node. Keep this storage off stack.
struct Intents {
    static constexpr unsigned small = 0x800, medium = 0x2000, large = 0x4400;
    uint8_t slots[5 * small + 3 * medium + 2 * large];
};

class Link {
public:
    // The caller owns a fresh dedicated bus with valid FIFO memory, intents and a unique client port.
    // The bus and buffers outlive this link. Kicks may signal the peer, never run it synchronously.
    Link(QcomGlink &glink, Intents &intents, uint32_t port) : bus(glink), client(port) {
        const QcomGlinkClient callbacks{state, packet};
        if (!qcom_qrtr_ipcrtr_port(client) || bus.broken) { stop(); return; }
        qcom_qrtr_init(&router, 1, send, this);
        channel = qcom_glink_channel(&bus, "IPCRTR", Intents::small, 10, intents.slots, &callbacks, this, 0);
        if (!channel) { stop(); return; }
        // QcomGlink.c:140–147,188–212. The uniform stride only initializes local[]. Advertise and reset use each
        // fixed slot's own size and pointer. Lay out the two larger groups once, before the first poll.
        unsigned offset = 5 * Intents::small;
        for (unsigned i = 5; i < 10; ++i) {
            auto &slot = channel->local[i];
            slot.data = intents.slots + offset;
            slot.size = i < 8 ? Intents::medium : Intents::large;
            offset += slot.size;
        }
    }
    Link(const Link &) = delete;
    Link &operator=(const Link &) = delete;
    ~Link() {
        session = nullptr;
        if (channel) qcom_glink_disconnect(&bus);
    }

    bool failed() const { return stopped; }
    void stop() {
        stopped = true;
        if (session) session->cancel();
        session = nullptr;
    }
    bool discover(Peer &peer) const {
        if (stopped || !channel->up || !router.hello_sent || !router.hello_received || !server) return false;
        peer = {router.remote_node, server, client};
        return true;
    }

    // Poll exclusively through this owner. Keep the session and scratch alive through stop() or the final
    // operation on this link and bus. The destructor discards the bus without accessing the borrowed session.
    bool attach(Session &s) {
        Peer peer;
        if (session || !discover(peer) || s.step() != Session::Step::Register || s.waiting() ||
            s.endpoint.node != peer.node || s.endpoint.server != peer.server || s.endpoint.client != peer.client ||
            qcom_qrtr_add_client(&router, client, data, this)) return false;
        session = &s;
        return true;
    }

    // ICNSS2 main.c:1557–1589,2069–2111 and if_ipci.c:100–135. The simulation must explicitly
    // reach hif_wlan_enable inside the probe after cold power-off/on. No register or power operation
    // here. Mission acknowledges MODE only. CE setup, IRQs and probe completion are separate.
    bool beginEnable(const Memory &mem, const char *version, const int *milliC) {
        return drained() && session->stageConfig(mem, version, milliC);
    }

    // One bounded GLINK poll, existing flow-control work, at most one QMI request. QcomGlinkAgain retains
    // the same packet in caller memory. On a fresh owner event only the QRTR header and padding are rewritten.
    void poll() {
        if (stopped) return;
        if (qcom_glink_poll(&bus) < 0 || (router.hello_received && !channel->remote_open)) stop();
        if (stopped || !channel->up) return;
        if (!router.hello_sent) qcom_qrtr_start(&router);
        if (stopped || !router.hello_sent || qcom_qrtr_poll(&router) < 0 || !session) return;
        if (!outgoing) outgoing = session->next();
        if (session->step() == Session::Step::Stopped) { stop(); return; }
        auto &frame = session->ram.packet;
        if (outgoing && !qcom_qrtr_send_buffer(&router, frame, sizeof frame, client, router.remote_node, server, outgoing))
            outgoing = 0;
    }

    // A final confirmed indication can finish the exchange while both the GLINK return and QRTR response
    // are blocked. Keep servicing the two endpoints until the peer has drained all returns as well.
    bool drained() const {
        if (stopped || !session || !session->finished() || !channel->up || bus.broken ||
            outgoing || router.resume_owed || bus.reply_due ||
            *bus.tx.head != *bus.tx.tail || *bus.rx.head != *bus.rx.tail) return false;
        for (unsigned i = 0; i < channel->intent_count; ++i)
            if (channel->local[i].done_due || channel->local[i].fill) return false;
        for (const auto &slot : channel->remote)
            if (slot.valid && slot.busy) return false;
        return true;
    }

private:
    QcomGlink &bus;
    const uint32_t client;
    QcomGlinkChannel *channel = nullptr;
    QcomQrtr router{};
    Session *session = nullptr;
    uint32_t server = 0, outgoing = 0;
    bool stopped = false;

    static void state(void *ctx, QcomGlinkChannel *, int up) {
        if (!up) static_cast<Link *>(ctx)->stop();
    }
    static int send(void *ctx, const uint8_t *frame, uint32_t n) {
        Link &l = *static_cast<Link *>(ctx);
        // HELLO can arrive before all our intents fit. Keep discovery across up (Sm8750Qrtr.c:243–272).
        if (l.stopped || !l.channel->up) return -1;
        int rc = qcom_glink_send(&l.bus, l.channel, frame, n);
        if (rc && rc != QcomGlinkAgain) l.stop();
        return rc;
    }
    static void packet(void *ctx, QcomGlinkChannel *, const uint8_t *bytes, uint32_t n) {
        Link &l = *static_cast<Link *>(ctx);
        if (l.stopped) return;
        const bool hello = l.router.hello_received;
        if (qcom_qrtr_receive_ipcrtr(&l.router, bytes, n, l.client, l.session ? l.server : 0) ||
            (hello && !l.router.hello_received)) { l.stop(); return; }
        // Check after EACH packet. A withdrawal and reannouncement can occur in the same GLINK poll.
        uint32_t found = 0;
        for (uint32_t i = 0; i < l.router.remote_count; ++i) {
            const auto &r = l.router.remote[i];
            if (r.service != sm8750wifi::kWlfwService || r.instance != instance) continue;
            if (found) { l.stop(); return; }
            found = r.port;
        }
        if (l.server && l.server != found) { l.stop(); return; }
        l.server = found;
    }
    static void data(void *ctx, QcomQrtr *, uint32_t to, uint32_t node, uint32_t from, const uint8_t *payload, uint32_t n) {
        Link &l = *static_cast<Link *>(ctx);
        // INIT may belong to the completed PHY/AUX exchange even while QDSS is still queued.
        if (l.outgoing && (l.session->step() != Session::Step::Trace || !n || payload[0] != sm8750wifi::kQmiIndication))
            return;
        l.session->receive({node, from, to}, payload, n);
        if (l.session->step() == Session::Step::Stopped) l.stop();
    }
};

}  // namespace ivy::wlan
