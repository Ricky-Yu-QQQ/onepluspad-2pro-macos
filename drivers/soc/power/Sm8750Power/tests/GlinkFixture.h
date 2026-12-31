// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "AlorPeerFixture.h"
#include "SmemGlink.h"

struct GlinkFixture : PeerFixture {
    SmemGlink edge = {};
    volatile uint32_t *d = add(478, 32);
    volatile uint32_t *rx = nullptr;
    uint8_t storage[256] = {};

    void publish() { rx = add(480, 512); }
    int open(bool early = true) {
        return edge.open(mem, part, [this](const auto &p, uint16_t id, unsigned bytes) {
            int rc = qcom_smem_alloc(&mem, &p, id, bytes);
            return rc == QcomSmemExists ? 0 : rc;
        }, early, nullptr);
    }
    void message(unsigned cmd, unsigned channel, const char *name = nullptr) {
        const auto i = d[3] / 4;
        unsigned bytes = 0;
        if (name) { while (name[bytes]) ++bytes; ++bytes; }
        assert(i * 4 + 8 + bytes <= 512 && i % 2 == 0);
        rx[i] = (channel << 16) | cmd;
        rx[i + 1] = bytes;
        auto *payload = reinterpret_cast<volatile uint8_t *>(rx + i + 2);
        for (unsigned n = 0; n < bytes; ++n) payload[n] = name[n];
        d[3] = (i * 4 + 8 + bytes + 7) & ~7u;
    }
    QcomGlinkChannel *channel(const char *name, const QcomGlinkClient &client, void *ctx) {
        auto *c = qcom_glink_channel(&edge.bus, name, 256, 1, storage, &client, ctx, 0);
        assert(c);
        return c;
    }
};
