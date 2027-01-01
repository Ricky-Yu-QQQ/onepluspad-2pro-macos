// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO SM8845 ffca9066, wlan/fw-api/fw: wmi_tlv_defs.h:6127–6143,
// wmi_unified.h:3263–3282,3336–3453 and wlan_defs.h:489–505,755–776.
#pragma once
#include "IvyTransport.h"
#include "WifiWmiService.h"

namespace ivy::wlan {

// One complete service event. No borrowed pointers into Transport's receive buffer.
// These are wire facts, not an allocation plan or a WMI_READY indication.
struct ServiceEvent {
    enum Kind { Invalid, Other, Available, Base, NeedsMemory } kind = Invalid;
    sm8750wifi::WmiServiceReady caps{};
    uint32_t abi[6]{};
    struct Request { uint32_t id, unitBytes, unitInfo, units; };
    static constexpr unsigned limit = 16;
    Request requests[limit]{};

    // The integrated replay accepts only the documented fixed sizes, in order,
    // including the two variable arrays even when their lengths are zero.
    static ServiceEvent decode(const Message &message)
    {
        using namespace sm8750wifi;
        if (message.state == Message::Invalid) return {};
        if (message.state != Message::Payload || message.service != kSvcWmiControl) return {Other};
        if (!message.data || message.length < kWmiCmdHeaderBytes) return {};
        const uint32_t id = wmiEventId(message.data, message.length);
        if (id != kWmiEvtServiceReady && id != kWmiEvtServiceAvailable) return {Other};

        const auto *payload = message.data + kWmiCmdHeaderBytes;
        const auto *at = payload;
        const uint32_t size = message.length - kWmiCmdHeaderBytes;
        uint32_t left = size;
        auto take = [&](uint32_t tag, WmiTlvRef &t) {
            return wmiNext(at, left, t) && t.tag == tag;
        };

        ServiceEvent result;
        WmiTlvRef fixed, bitmap;
        if (id == kWmiEvtServiceAvailable) {
            if (!take(kWmiTagServiceAvailableEvent, fixed) || fixed.length != 20 ||
                !take(kWmiTagArrayUint32, bitmap) || bitmap.length % 4 || left) return {};
            // wmi_services.h:205–219,458–472. A second event at 256, or the
            // variable bitmap above, covers later services, never service 178.
            const uint32_t offset = wmiGet(fixed.value, 0);
            if (offset < kWmiSvcExtFirst) return {};
            if (offset != kWmiSvcExtFirst) return {Other};
            if (!wmiParseServiceAvailable(result.caps, payload, size)) return {};
            result.kind = Available;
            return result;
        }

        WmiTlvRef reg, memory, modes;
        if (!take(kWmiTagServiceReadyEvent, fixed) || fixed.length != 128 ||
            !take(kWmiTagHalRegCapabilities, reg) || reg.length != 56 ||
            !take(kWmiTagArrayUint32, bitmap) || bitmap.length != 128 ||
            !take(kWmiTagArrayStruct, memory) || !take(kWmiTagArrayUint32, modes) || left ||
            !wmiParseServiceReady(result.caps, payload, size)) return {};
        const unsigned count = result.caps.memRequests;
        if (count > limit || memory.length != count * 20 ||
            modes.length % 4 || result.caps.dbsHwModes != modes.length / 4) return {};
        at = memory.value;
        left = memory.length;
        for (unsigned i = 0; i < count; ++i) {
            WmiTlvRef req;
            if (!take(kWmiTagHostMemRequest, req) || req.length != 16) return {};
            result.requests[i] = {wmiGet(req.value, 0), wmiGet(req.value, 1),
                                  wmiGet(req.value, 2), wmiGet(req.value, 3)};
        }
        for (unsigned i = 0; i < 6; ++i) result.abi[i] = wmiGet(fixed.value, 1 + i);
        result.kind = count ? NeedsMemory : Base;
        return result;
    }
};

} // namespace ivy::wlan
