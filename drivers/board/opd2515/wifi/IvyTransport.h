// SPDX-License-Identifier: BSD-2-Clause-Patent
// One serialized WCN7750 exchange over the local host queues. Firmware and bus operations stay outside.
#pragma once
#include "IvyQueues.h"
#include "WifiHtc.h"

namespace ivy::wlan {

struct Message {
    enum State { Wait, Advanced, Credits, Payload, Diagnostic, Invalid } state;
    uint16_t service = 0;
    const uint8_t *data = nullptr;
    uint32_t length = 0;
};

class Transport {
public:
    enum Phase { AwaitReady, AwaitHtt, AwaitWmi, Established, Stopped };

    // Exclusive use of freshly created queues. Both objects live off stack. Only the simulated peer
    // may access the backing during the exchange, between calls. Established means HTC setup sent.
    explicit Transport(Queues &fresh) : queues(fresh) {
        sm8750wifi::htcBegin(htc);
        if (!queues.layout().bytesUsed()) phase = Stopped;
        // ce_main.c:1251–1299,4093–4102. Direct link moves the control service to the HTT uplink.
        htc.ep[0].ulPipe = controlPipe(queues.layout().direct());
    }
    Transport(const Transport &) = delete;
    Transport &operator=(const Transport &) = delete;
    Phase state() const { return phase; }
    const sm8750wifi::Htc &protocol() const { return htc; }

    Transfer reap(unsigned pipe) {
        if (phase == Stopped || !queues.local(pipe) || pipes[pipe].receive) return {Transfer::Invalid, 0};
        Transfer t = queues.reap(pipe);
        if (t.state == Transfer::Invalid) phase = Stopped;
        return t;
    }

    Transfer send(uint16_t service, const uint8_t *bytes, uint32_t length) {
        using namespace sm8750wifi;
        if (phase != Established || !bytes || !length) return {Transfer::Invalid, 0};
        if (service == kSvcHttData) return transmit(data, bytes, length);
        if (service == kSvcWmiControl) return transmit(control, bytes, length);
        return {Transfer::Invalid, 0};
    }

    // One completed message, with a payload valid until the next receive. An invalid transcript
    // ends the exchange. A wait never advances a partial frame or requests a retry from the peer.
    Message receive(unsigned pipe) {
        using namespace sm8750wifi;
        if (phase == Stopped || !queues.local(pipe) || !pipes[pipe].receive) return {Message::Invalid};
        const Transfer t = queues.receive(pipe, frame, sizeof frame);
        if (t.state == Transfer::Wait) return {Message::Wait};
        if (t.state != Transfer::Done) return fail();
        // htc_services.h:62 and ce_main.c:6614–6626. CE7 is a receive-only diagnostic route.
        // Return opaque bytes, never pass them through the control or credit state machine.
        if (pipe == 7) return {Message::Diagnostic, 0x107, frame, t.count};
        if (t.count < kHtcHeaderBytes) return fail();
        const uint8_t endpoint = frame[0], flags = frame[1];
        const uint32_t body = htcdetail::get32(frame) >> kHtcHdrLengthShift;
        if (body + kHtcHeaderBytes != t.count || endpoint >= kHtcEndpoints || !htc.ep[endpoint].used ||
            htc.ep[endpoint].dlPipe != pipe) return fail();
        if (phase != Established) {
            // OPPO htc.c:762–770 requires extended READY. Only the 12-byte form and metadata-free
            // 12-byte connect responses (htc.h:204–218,270–285) are modeled here.
            if (endpoint || flags || body != 12) return fail();
            const HtcRx rx = htcReceive(htc, frame, t.count);
            if (rx.kind != kHtcControl || !handshake(rx)) return fail();
            return {Message::Advanced};
        }

        // htcReceive applies credits before returning the body. Require a complete supported envelope
        // before calling it, including the body on endpoint zero and the entire list of credit records.
        if (flags & ~kHtcFlagTrailerPresent) return fail();
        const uint32_t trailer = flags ? frame[4] : 0;
        if (!body || trailer > body || (flags && trailer < kHtcRecordHeaderBytes)) return fail();
        if ((!endpoint && body != trailer) || (body - trailer + kHtcHeaderBytes > htc.ep[endpoint].maxMessage))
            return fail();
        if (trailer && !creditsValid(frame + t.count - trailer, trailer)) return fail();
        const HtcRx rx = htcReceive(htc, frame, t.count);
        if (rx.kind == kHtcNothing) return {Message::Credits};
        if (rx.kind != kHtcPayload) return fail();
        return {Message::Payload, htc.ep[endpoint].service, rx.payload, rx.length};
    }

private:
    Queues &queues;
    sm8750wifi::Htc htc;
    Phase phase = AwaitReady;
    uint8_t data = 0, control = 0;
    uint8_t frame[pipes[2].limit];

    Message fail() { phase = Stopped; return {Message::Invalid}; }

    // WifiLink.h::onControl with HTT present. Require both services. No continuation on refusal.
    bool handshake(const sm8750wifi::HtcRx &rx) {
        using namespace sm8750wifi;
        uint8_t request[12];
        uint32_t n;
        if (phase == AwaitReady) {
            if (!htcParseReady(htc, rx.payload, rx.length) || htc.endpoints < 3) return false;
            n = htcBuildConnect(request, sizeof request, kSvcHttData, 0, false);
            phase = AwaitHtt;
        } else {
            const bool wmi = phase == AwaitWmi;
            const uint32_t offered = htcAllocatable(htc.credits);
            HtcConnect response;
            uint8_t up = 0, down = 0;
            // htc.h:278–281,406–409. Our request leaves LookAheadV2 clear. The peer's capability
            // alone cannot select the new format, and does not imply any extra metadata.
            if (!htcParseConnectResp(htc, rx.payload, rx.length, response) || rx.payload[8] ||
                response.service != (wmi ? kSvcWmiControl : kSvcHttData) || response.endpoint >= htc.endpoints ||
                response.maxMessage <= kHtcHeaderBytes || !linkdetail::pipesOf(response.service, up, down) ||
                !htcEndpointOpen(htc, response, up, down, wmi, offered)) return false;
            if (!wmi) {
                data = response.endpoint;
                n = htcBuildConnect(request, sizeof request, kSvcWmiControl, offered, true);
                phase = AwaitWmi;
            } else {
                control = response.endpoint;
                n = htcBuildSetupComplete(request, sizeof request);
                phase = Established;
            }
        }
        // Three control messages fit without a peer completion on either fresh uplink.
        if (!n || transmit(0, request, n).state != Transfer::Done) return false;
        htc.setupSent = phase == Established;
        return true;
    }

    Transfer transmit(uint8_t endpoint, const uint8_t *bytes, uint32_t length) {
        using namespace sm8750wifi;
        auto &ep = htc.ep[endpoint];
        // Bound a complete outbound frame by both the local pipe and the endpoint's offer.
        if (length > pipes[ep.ulPipe].limit - kHtcHeaderBytes) return {Transfer::Invalid, 0};
        const uint32_t total = length + kHtcHeaderBytes;
        if (total > ep.maxMessage || (ep.creditFlow && htcCreditsFor(htc, total) > htcAllocatable(htc.credits)))
            return {Transfer::Invalid, 0};
        // htc_send.c:898–901,1251–1305 and htc_services.c:346–349. The endpoint is the CE tag.
        // Request credits when the remaining balance is at most one maximum message.
        return queues.submit(ep.ulPipe, total, endpoint, [&](uint8_t *out) {
            if (!htcTakeCredits(htc, endpoint, total)) return false;
            const bool ask = ep.creditFlow && uint32_t(ep.credits) <= htcCreditsFor(htc, ep.maxMessage);
            htcHeader(out, endpoint, length, ask ? kHtcFlagNeedCreditUpdate : 0, ep.sequence++);
            for (uint32_t j = 0; j < length; ++j) out[kHtcHeaderBytes + j] = bytes[j];
            ++htc.tx;
            ++ep.sent;
            return true;
        });
    }

    // htc_recv.c:675–729. Only complete credit records for the single credited WMI endpoint.
    bool creditsValid(const uint8_t *p, uint32_t n) const {
        using namespace sm8750wifi;
        uint32_t owed = htcAllocatable(htc.credits) - uint32_t(htc.ep[control].credits);
        while (n) {
            if (n < kHtcRecordHeaderBytes || p[0] != kHtcRecordCredits) return false;
            const uint32_t size = p[1];
            p += kHtcRecordHeaderBytes;
            n -= kHtcRecordHeaderBytes;
            if (!size || size > n || size % kHtcCreditReportBytes) return false;
            for (uint32_t i = 0; i < size; i += kHtcCreditReportBytes) {
                if (p[i] != control || p[i + 1] > owed) return false;
                owed -= p[i + 1];
            }
            p += size;
            n -= size;
        }
        return true;
    }
};

}  // namespace ivy::wlan
