// SPDX-License-Identifier: BSD-2-Clause-Patent
// One serialized client of PMIC_RTR_SOCCP_APPS. No controls, reads only.
// Stock oplus_hal_adsp.{c,h}: OEM_READ_BUFFER 500 ms, ordinary properties 2500 ms.
// Admission to the native queue is the start of the freshness limit, not proof of TX.
#pragma once
#include "BatteryWire.h"
#include "ErhaiPowerBoard.h"

namespace ivy {
struct Gauge {
    enum Phase { Offline, Idle, Scalar, Drain, Sample, Cycles, WaitCycles };
    enum Job { Park, Delay, Send, Publish, Clear };
    struct Work {
        uint8_t bytes[PBM_REQUEST_BYTES];
        unsigned length, delayMs;
        uint64_t epoch;
    };

    PbmState battery;
    Phase phase;
    uint64_t due, nextSample, epoch;
    bool paused, stopped, stale, wantCycles, noCycles;

    void link(bool up) {
        if (stopped) return;
        ++epoch;
        stale = true;
        phase = up ? Idle : Offline;
        nextSample = 0;
        wantCycles = up;
        noCycles = false;
        pagani_bm_init(&battery);
        battery.layout = PbmLayoutSoccp;
    }
    void sleep(bool value) {
        if (stopped || paused == value) return;
        paused = value;
        ++epoch;
        stale = true;
        if (phase == Offline) return;
        if (phase == WaitCycles) noCycles = true;
        if (phase == Scalar && battery.in_flight) phase = Drain;
        else if (phase != Drain) phase = Idle;
        wantCycles = !noCycles;
        nextSample = 0;
    }
    void stop() { link(false); stopped = true; }

    // Without transaction IDs an expired GET and its replacement would be indistinguishable.
    // A missing OEM reply, on its own opcode, never holds up scalar battery reporting.
    void expire(uint64_t now) {
        if (now < due) return;
        if (phase == Scalar && battery.in_flight) {
            phase = Drain;
            stale = true;
        } else if (phase == WaitCycles) {
            noCycles = true;
            phase = Idle;
        }
    }

    bool receive(const uint8_t *data, unsigned size, uint64_t now) {
        expire(now);
        if (phase == WaitCycles) {
            if (!ivy_read_cycles(&battery, data, size)) return false;
            phase = Idle;
            return true;
        }
        if ((phase != Scalar && phase != Drain) || !battery.in_flight) return false;
        const unsigned outcome = pagani_bm_receive(&battery, data, size);
        if (outcome == PbmIgnored) return false;
        if (phase == Drain) {
            // Drain exactly one matching response. Discard all fields of this partial sample.
            phase = Idle;
            nextSample = 0;
        } else if (outcome == PbmCycleDone) {
            phase = Sample;
        }
        return true;
    }

    Job next(uint64_t now, Work &out) {
        if (stopped || paused) return Park;
        expire(now);
        if (stale) { stale = false; return Clear; }
        if (phase == Offline || phase == Drain) return Park;
        if ((phase == Idle && now < nextSample) || phase == WaitCycles || (phase == Scalar && battery.in_flight)) {
            out.delayMs = static_cast<unsigned>((phase == Idle ? nextSample : due) - now);
            return Delay;
        }
        if (phase == Idle) {
            // Keep only the independent cycle count between samples.
            const bool known = pagani_bm_has(&battery, PbmCycles);
            const int count = battery.value[PbmCycles];
            pagani_bm_init(&battery);
            battery.layout = PbmLayoutSoccp;
            if (known) {
                battery.value[PbmCycles] = count;
                battery.valid = pagani_bm_bit(PbmCycles);
            }
            pagani_bm_refresh(&battery, 0);
            phase = Scalar;
        }
        if (phase == Sample) {
            out.epoch = epoch;
            phase = wantCycles ? Cycles : Idle;
            nextSample = now + erhaipower::kGaugeIntervalMs;
            return Publish;
        }
        if (phase == Cycles) {
            ivy_cycle_request(out.bytes);
            out.length = 16;
            wantCycles = false;
            phase = WaitCycles;
            due = now + 500;
        } else {
            out.length = pagani_bm_next(&battery, out.bytes);
            due = now + 2500;
        }
        return Send;
    }
    void refused(uint64_t now) {
        if (phase == Scalar) {
            pagani_bm_timeout(&battery);
            stale = true;
        }
        phase = Idle;
        nextSample = now + erhaipower::kGaugeIntervalMs;
    }
    // IORegistry publication runs without the messaging lock. A DOWN/suspend/stop
    // in that window supersedes it, including any pending emergency decision.
    bool finish(const Work &w, bool ok, bool critical) {
        if (!ok || paused || stopped || phase == Offline || epoch != w.epoch) {
            stale = true;
            return false;
        }
        return critical;
    }
};
}
