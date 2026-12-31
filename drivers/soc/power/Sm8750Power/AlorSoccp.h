// SPDX-License-Identifier: BSD-2-Clause-Patent
// Alor boots SoCCP before XNU. Attach via the existing SMP2P edge, never reset it or issue PAS.
// alor.dtsi:1337-1356,3394-3458 and qcom_q6v5.c:711-764 in the SM8845 Android kernel.
#pragma once
#include "QcomSmem.h"
#include "QcomSmp2p.h"

struct AlorSoccp {
    static constexpr unsigned pid = 19, rx = 617, tx = 616, timeoutMs = 500;
    static constexpr uint32_t ready = 1u << 1, fatal = 1, ping = 1u << 8, pong = 1u << 9;
    enum State { Absent, Invalid, Busy, Prepared, Waiting, Attached, Timeout, Lost };

    QcomSmemPartition part;
    QcomSmp2p peer;
    State state;
    int slave;
    uint32_t restart;
    uint64_t deadline;

    static bool live(uint32_t word) { return (word & (ready | fatal)) == ready; }

    // Single DSP worker, with the TCSR mutex held only over the SMEM claim. A published
    // master may belong to another owner. Never clear it, even on a warm start.
    bool prepare(const QcomSmem &mem) {
        if (state != Absent || qcom_smem_partition(&mem, 0, pid, &part)) return false;
        state = Invalid;
        auto *in = qcom_smem_words(&mem, &part, rx, QCOM_SMP2P_ITEM_BYTES);
        if (qcom_smp2p_check_in(in, 0, pid)) return false;
        peer.in = in;
        restart = in[4] & QCOM_SMP2P_FLAG_RESTART_DONE;
        slave = qcom_smp2p_find_in(&peer, "slave-kernel");
        if (slave < 0) return false;
        const uint32_t bits = qcom_smp2p_in_value(&peer, slave);
        if (!live(bits) || (bits & pong)) return false;

        const int rc = qcom_smem_alloc(&mem, &part, tx, QCOM_SMP2P_ITEM_BYTES);
        if (rc && rc != QcomSmemExists) return false;
        auto *out = qcom_smem_words(&mem, &part, tx, QCOM_SMP2P_ITEM_BYTES);
        if (!out) return false;
        for (unsigned i = 0; i < QCOM_SMP2P_ITEM_BYTES / 4; ++i)
            if (out[i]) { state = Busy; return false; }
        if (qcom_smp2p_init_out(&peer, out, 0, pid, in) || qcom_smp2p_add_entry(&peer, "master-kernel") != 0)
            return false;
        state = Prepared;
        return true;
    }

    // First step after releasing the mutex samples the baseline again. Subsequent steps
    // run on IPCC, wake drain and the bounded worker wait. No periodic poll.
    template<class Clock, class Ring> void step(Clock now, Ring ring) {
        if (state != Prepared && state != Waiting && state != Attached) return;
        uint32_t bits = 0, changed = 0;
        bool notify = qcom_smp2p_service(&peer, "slave-kernel", &bits, &changed) != 0;
        const bool ok = live(bits) && slave == qcom_smp2p_find_in(&peer, "slave-kernel") &&
                        restart == (peer.in[4] & QCOM_SMP2P_FLAG_RESTART_DONE);
        const uint64_t observed = now();
        const bool waiting = state == Waiting;
        if (!ok) {
            state = Lost;
        } else if (state == Prepared) {
            if ((bits & pong) || qcom_smp2p_update_out(&peer, 0, ~0u, ping)) {
                state = Lost;
            } else {
                deadline = observed + timeoutMs;
                state = Waiting;
                notify = true;
            }
        } else if (waiting) {
            if (observed >= deadline) state = Timeout;
            else if (bits & changed & pong) state = Attached;
        }
        if (waiting && state != Waiting) {
            if (qcom_smp2p_update_out(&peer, 0, ping, 0)) state = Lost;
            notify = true;
        }
        if (notify) ring();
    }
};
