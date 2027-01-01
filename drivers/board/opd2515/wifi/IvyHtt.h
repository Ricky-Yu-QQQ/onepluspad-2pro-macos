// SPDX-License-Identifier: BSD-2-Clause-Patent
// Ivy A.32, qca_cld3_wcn7750 htt_soc_attach_target. OPPO SM8845 ffca9066:
// dp_htt.c:349–388,451–465,4648–4680 and fw-api/fw/htt.h:584–594,1020,12514–12537.
#pragma once
#include "IvyTransport.h"
#include "WifiHttVersion.h"

namespace ivy::wlan {

// One HTT transaction in an offline transcript. The caller owns ordering.
// A version response does not establish WMI readiness or configure any rings.
struct VersionEvent {
    enum Kind { Invalid, Other, Unsupported, WrongMajor, Compatible } kind = Invalid;
    uint32_t major = 0, minor = 0;

    // A.32 sends only the type word, implicitly offering TCL metadata V1.
    static Transfer request(Transport &transport) {
        constexpr uint8_t bytes[] = {sm8750wifi::kHttMsgVersionReq, 0, 0, 0};
        return transport.send(sm8750wifi::kSvcHttData, bytes, sizeof bytes);
    }

    static VersionEvent decode(const Message &message) {
        using namespace sm8750wifi;
        if (message.state == Message::Invalid) return {};
        if (message.state != Message::Payload || message.service != kSvcHttData) return {Other};
        if (!message.data || message.length < 4) return {};
        const uint32_t header = htcdetail::get32(message.data);
        if ((header & 0xffu) != kHttT2hVersionConf) return {Other};
        // A confirmation can carry options, including an explicit V1. This
        // profile recognizes only a plain version word with the reserved byte clear.
        if (message.length % 4) return {};
        if (message.length != 4 || (header >> 24)) return {Unsupported};
        const uint32_t major = httVersionMajor(header);
        return {major == kHttVersionMajor ? Compatible : WrongMajor, major, httVersionMinor(header)};
    }
};

} // namespace ivy::wlan
