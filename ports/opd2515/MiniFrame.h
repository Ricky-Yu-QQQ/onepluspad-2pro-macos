// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

extern "C" uint64_t opd2515_coord_session(void);
extern "C" void opd2515_coord_frame(uint64_t);

namespace opd2515_coord {
// Each output has one pending direct flip. Forget it on a failed next
// submission, software retirement, or power loss. Polling a clear CTL twice
// must never turn the same buffer into a second frame.
struct Pending {
    uint64_t token;

    void arm(uint64_t session = 0) {
        __atomic_store_n(&token, session, __ATOMIC_RELEASE);
    }

    void complete(bool done, bool live) {
        if (done || !live) {
            const uint64_t session = __atomic_exchange_n(&token, 0, __ATOMIC_ACQ_REL);
            if (live && session) opd2515_coord_frame(session);
        }
    }
};

// No locks or work submissions from the display/encoder callbacks. Sample
// time before the final session check so a preempted old callback cannot
// cross the GPU worker's new session boundary with a fresh timestamp.
struct Frames {
    uint64_t last;

    void observe(uint64_t session, uint64_t now) {
        if (!session || session != opd2515_coord_session()) return;
        auto seen = newest();
        while (now > seen && !__atomic_compare_exchange_n(
                   &last, &seen, now, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {}
    }

    uint64_t newest() const {
        return __atomic_load_n(&last, __ATOMIC_ACQUIRE);
    }
};

inline void encoded(uint32_t bytes) {
    if (bytes) {
        const auto session = opd2515_coord_session();
        if (session) opd2515_coord_frame(session);
    }
}
} // namespace opd2515_coord
