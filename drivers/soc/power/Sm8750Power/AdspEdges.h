// SPDX-License-Identifier: BSD-2-Clause-Patent
// One GLINK worker, one IPC router. On Alor only the power client uses AP/19.
// alor.dtsi:3432-3466,3607-3625 and qti_pmic_glink.c:493-523.
#pragma once
#include "SmemGlink.h"
#include "Sm8750AdspContract.h"
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

struct AdspEdges {
    SmemGlink dsp;
#if defined(XNU_SOC_SM8845)
    SmemGlink soccp;
    static constexpr const char *power = "PMIC_RTR_SOCCP_APPS";
#else
    static constexpr const char *power = "PMIC_RTR_ADSP_APPS";
#endif

    static bool reserved(const char *name) { return !strcmp(name, "IPCRTR") || !strcmp(name, power); }

    SmemGlink *route(const char *name) {
#if defined(XNU_SOC_SM8845)
        if (!strcmp(name, power)) return &soccp;
        if (!strcmp(name, "PMIC_RTR_ADSP_APPS")) return nullptr;
#else
        if (!strcmp(name, "PMIC_RTR_SOCCP_APPS")) return nullptr;
#endif
        return &dsp;
    }

    void poll(const QcomSmem &mem) {
#if defined(XNU_SOC_SM8845)
        if (soccp.active()) {
            soccp.poll(mem);
            if (soccp.bus.broken) qcom_glink_disconnect(&soccp.bus);
        }
#endif
        dsp.poll(mem);
    }

    bool dspChannelUp() const {
        if (dsp.active())
            for (const auto &channel : dsp.bus.channel)
                if (channel.used && channel.up) return true;
        return false;
    }
    bool pending() const {
#if defined(XNU_SOC_SM8845)
        if (soccp.pending()) return true;
#endif
        return dsp.pending();
    }
    bool retry() const {
#if defined(XNU_SOC_SM8845)
        if (soccp.active() && soccp.bus.retry_pending) return true;
#endif
        return dsp.active() && dsp.bus.retry_pending;
    }
};

// The producer copies these numbers with the message. Only the DSP worker
// changes the transport generation or consumes the queue, including on retries.
struct AdspSession {
#if defined(XNU_SOC_SM8845)
    bool bound;
    uint32_t link, power;

    bool current() const {
        if (!bound) return true;
        Sm8750AdspHealth h;
        sm8750_adsp_health(&h);
        return sm8750_adsp_same_session(&h, link, power);
    }
#endif
};

// Access under the client lock. DSP clients retain the original queue-before-OPEN contract.
// A power request for an old SoCCP session must never reach its replacement.
struct AdspQueue {
    SmemGlink *edge;
    uint32_t head, count;
    bool connected;
#if defined(XNU_SOC_SM8845)
    uint32_t powerGeneration;
#endif

    bool dsp(const AdspEdges &edges) const { return edge == &edges.dsp; }
    void powerState(bool up) {
#if defined(XNU_SOC_SM8845)
        if (up && !connected) ++powerGeneration;
#endif
        connected = up;
        if (!up) head = count = 0;
    }
    bool room(const AdspEdges &edges, uint32_t slots, uint32_t reserve) const {
        return (dsp(edges) || connected) && reserve < slots && count < slots - reserve;
    }
};
