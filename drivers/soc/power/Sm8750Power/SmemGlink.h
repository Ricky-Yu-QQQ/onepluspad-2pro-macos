// SPDX-License-Identifier: BSD-2-Clause-Patent
// Qualcomm SMEM GLINK transport. Each remote PID has an independent instance.
// qcom_glink_smem.c:35-37,80-91,307-344,377-383 in the SM8845 Android kernel.
#pragma once
#include "QcomGlink.h"
#include "QcomSmem.h"

struct SmemGlink {
    static constexpr unsigned desc = 478, txId = 479, rxId = 480, txBytes = 0x4000;
    QcomGlink bus;
    QcomSmemPartition part;
    uint32_t lastHead;
    bool started;

    // Caller supplies the existing allocator with the TCSR lock. Only reset the AP cursors.
    // A late attach must not reset an outstanding transaction from another AP owner.
    template<class Alloc> int open(const QcomSmem &mem, const QcomSmemPartition &p, Alloc alloc,
                                   bool early, void (*kick)(void *)) {
        if (started) return QcomSmemExists;
        int rc = alloc(p, desc, 32);
        if (rc) return rc;
        auto *d = qcom_smem_words(&mem, &p, desc, 32);
        if (!d || (early && (d[0] || d[1] || d[2]))) return QcomSmemCorrupt;
        if ((rc = alloc(p, txId, txBytes))) return rc;
        auto *fifo = qcom_smem_words(&mem, &p, txId, txBytes);
        if (!fifo || !cursor(d[0], txBytes)) return QcomSmemCorrupt;
        part = p;
        const QcomGlinkFifo tx = {&d[1], &d[0], reinterpret_cast<volatile uint8_t *>(fifo), txBytes};
        QcomGlinkFifo rx = {&d[3], &d[2], nullptr, 0};
        if (!bindRx(mem, rx)) return QcomSmemCorrupt;
        qcom_glink_init(&bus, tx, rx, kick, nullptr);
        started = true;
        return 0;
    }

    bool active() const { return started && !bus.broken; }
    bool pending() const {
        return active() && bus.rx.data && *bus.rx.head != *bus.rx.tail && *bus.rx.head != lastHead;
    }

    void poll(const QcomSmem &mem) {
        if (!active()) return;
        if (!cursor(*bus.tx.tail, txBytes) || !cursor(*bus.tx.head, txBytes) ||
            !bindRx(mem, bus.rx) || (bus.rx.data && !cursor(*bus.rx.tail, bus.rx.length))) {
            bus.broken = 1;
            return;
        }
        lastHead = *bus.rx.head;
        qcom_glink_poll(&bus);
    }

private:
    static bool cursor(uint32_t at, uint32_t size) { return !(at & 7) && at < size; }
    bool bindRx(const QcomSmem &mem, QcomGlinkFifo &rx) const {
        if (!rx.data) {
            const uint32_t published = *rx.head;
            uint32_t at, size;
            const int rc = qcom_smem_find(&mem, &part, rxId, &at, &size);
            if (rc == QcomSmemMissing) return !published;
            if (rc || size < 16 || (size & 7)) return false;
            rx.data = mem.base + at;
            rx.length = size;
        }
        return cursor(*rx.head, rx.length);
    }
};
