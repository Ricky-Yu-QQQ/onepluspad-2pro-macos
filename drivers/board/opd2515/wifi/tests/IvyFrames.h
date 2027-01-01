// SPDX-License-Identifier: BSD-2-Clause-Patent
// Synthetic normal CE peer. Follow the posted descriptors, independently of the host's pool cursors.
#pragma once
#include "IvyTransport.h"
#include <cassert>
#include <cstring>
#include <vector>

namespace ivy::wlan::test {

using Bytes = std::vector<uint8_t>;

inline Bytes frame(uint8_t endpoint, Bytes payload, const Bytes &trailer = {}) {
    const unsigned length = unsigned(payload.size() + trailer.size());
    Bytes b{endpoint, uint8_t(trailer.empty() ? 0 : 2), uint8_t(length), uint8_t(length >> 8),
            uint8_t(trailer.size()), 0, 0, 0};
    b.insert(b.end(), payload.begin(), payload.end());
    b.insert(b.end(), trailer.begin(), trailer.end());
    return b;
}

inline Bytes ready(uint16_t credits = 4, uint16_t unit = 512) {
    return frame(0, {1, 0, uint8_t(credits), uint8_t(credits >> 8), uint8_t(unit), uint8_t(unit >> 8), 9, 0, 1, 0, 0, 0});
}

inline Bytes ack(uint8_t group, uint8_t ep, uint16_t limit) {
    return frame(0, {3, 0, 0, group, 0, ep, uint8_t(limit), uint8_t(limit >> 8), 0, 0, 0, 0});
}

inline Bytes report(uint8_t id, uint8_t count) { return {1, 4, 0, 0, id, count, 0, 0}; }

struct Radio {
    static constexpr Windows standard{0xb0200000, 0xb1000000, 0, 0xb01fe000, 4096, 0};
    static constexpr uint32_t size = 3 * 1024 * 1024;
    const Windows windows;
    std::vector<uint64_t> storage;
    uint8_t *base;
    Queues queues;
    Transport t;
    unsigned tx[8]{}, rx[8]{};

    explicit Radio(Windows w = standard)
        : windows(w), storage(size / 8), base(reinterpret_cast<uint8_t *>(storage.data())),
          queues(base, size, windows), t(queues) {}

    const Memory::Channel &pipe(unsigned i) { return *queues.layout().channel(i); }

    uint8_t *address(const uint8_t *desc, size_t bytes) {
        uint32_t low;
        std::memcpy(&low, desc, 4);
        assert(!desc[4] && low >= windows.ce && low - windows.ce + bytes <= size);
        return base + (low - windows.ce);
    }

    uint8_t *inject(unsigned i, const Bytes &msg) {
        const auto &d = pipe(i).queue, &s = pipe(i).status;
        unsigned slot = rx[i] % d.entries;
        assert(slot != d.ours && !msg.empty() && msg.size() <= pipe(i).shape.limit);
        auto *post = d.va + slot * 8;
        std::memcpy(address(post, msg.size()), msg.data(), msg.size());
        auto *status = s.va + slot * 16;
        status[2] = uint8_t(msg.size());
        status[3] = uint8_t(msg.size() >> 8);
        unsigned next = ++rx[i] % d.entries;
        *d.theirs = next * 2;
        *s.theirs = next * 4;
        return status;
    }

    Message put(unsigned i, const Bytes &msg) {
        inject(i, msg);
        return t.receive(i);
    }

    void take(unsigned i, uint8_t ep, const Bytes &expected, uint8_t sequence, uint8_t flags = 0) {
        const auto &q = pipe(i).queue;
        const unsigned slot = tx[i] % q.entries;
        assert(slot != q.ours);
        const auto *desc = q.va + slot * 16;
        const unsigned n = desc[6] + 256u * desc[7];
        assert(!desc[5] && n == expected.size() + 8 && desc[8] == ep && !desc[9]);
        auto bytes = frame(ep, expected);
        bytes[1] = flags;
        bytes[5] = sequence;
        assert(!std::memcmp(address(desc, n), bytes.data(), n));
        *q.theirs = (++tx[i] % q.entries) * 4;
    }

    void connect(uint16_t credits = 4, uint16_t unit = 512, uint16_t wmiLimit = 3520) {
        const unsigned up = windows.firmwareCaps & 2 ? 4 : 0;
        assert(t.state() == Transport::AwaitReady);
        assert(put(2, ready(credits, unit)).state == Message::Advanced && t.state() == Transport::AwaitHtt);
        take(up, 0, {2, 0, 0, 3, 8, 0, 0, 0}, 0);
        assert(put(2, ack(3, 1, 2048)).state == Message::Advanced && t.state() == Transport::AwaitWmi);
        take(up, 0, {2, 0, 0, 1, 0, uint8_t(credits > 255 ? 255 : credits), 0, 0}, 1);
        assert(put(2, ack(1, 8, wmiLimit)).state == Message::Advanced && t.state() == Transport::Established);
        take(up, 0, {5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 2);
        assert(t.protocol().setupSent && t.reap(up).count == 3 && t.reap(up).state == Transfer::Wait);
    }
};

}  // namespace ivy::wlan::test
