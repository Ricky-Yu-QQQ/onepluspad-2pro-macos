// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "shared/Governor.h"
#include "shared/A830Governor.h"
#include "shared/MiniDelays.h"

namespace opd2515_coord {
namespace gov = sm8750thermal::governor;

inline uint32_t cpuKhz(uint32_t khz, uint32_t pm, uint32_t ceiling) {
    if (pm >= gov::kBoostPermille) return ceiling;
    const uint64_t demand = uint64_t(khz) * pm / gov::kTargetPermille;
    return demand < ceiling ? uint32_t(demand) : ceiling;
}

// Keep the Mini sampler's Q16 interface. The upstream decay and interpolation
// only operate on integer values. No scheduler ABI or SCMI transport crosses over.
constexpr unsigned kShift = gov::kFracBits - 16;
static_assert(gov::kFracBits > 16 && gov::kFracBits < 32);
inline uint32_t retention(uint64_t ms) {
    return uint32_t((gov::remains(ms, 32) + (1ULL << (kShift - 1))) >> kShift);
}
inline uint32_t mix(uint32_t old, uint64_t target, uint32_t keep) {
    // CPU work is kHz times a duty of at most 1000/1000.
    return gov::moveToward(old, uint32_t(target), uint64_t(keep) << kShift);
}

// Single writer, the existing GPU worker. A zero clock denotes a timeless
// display sample (the legacy host API). The device supplies mach time in ns.
struct GpuWindow {
    A830Governor work;
    uint64_t epoch, idleNs, startNs, lastNs;

    uint32_t tick(uint64_t session, uint32_t mhz, uint64_t busy, uint64_t span,
                  uint64_t now = 0, uint64_t shown = 0, uint64_t (*boundary)() = nullptr) {
        if (!session && !epoch) return 0;
        if (!session || session != epoch || (lastNs && now <= lastNs)) {
            *this = {};
            epoch = session;
            // The worker sampled now before reading ownership. An old frame
            // can finish between the two. Fence it with a post-read cutoff.
            lastNs = now;
            startNs = session && boundary ? boundary() : now;
            return 0; // The measurement straddles an ownership or clock change.
        }
        return sample(session, mhz, busy, span, now, shown);
    }

    uint32_t sample(uint64_t session, uint32_t mhz, uint64_t busy, uint64_t span,
                    uint64_t now = 0, uint64_t shown = 0) {
        constexpr uint64_t idleLimit = 80000000;
        if (!session || !span || span >= idleLimit || !mhz || mhz > UINT32_MAX / 2000u) {
            *this = {};
            return 0;
        }
        if (session != epoch || (!busy && idleNs + span >= idleLimit)) {
            *this = {};
            epoch = session;
            lastNs = startNs = now;
            if (!busy) return 0;
        }
        lastNs = now;
        idleNs = busy ? 0 : idleNs + span;
        if (shown > startNs && shown <= now) work.shown(shown);
        const uint32_t pm = busy >= span ? 1000u : uint32_t(busy * 1000u / span);
        work.window(now, mhz * 1000u, pm);
        const uint32_t ask = work.khz();
        return ask / 1000u + (ask % 1000u >= 500u); // nearest MHz for the existing status counter
    }

    // An OPP must cover the entire request, e.g. 301802 kHz must exceed 301 MHz.
    uint32_t requiredMhz() const {
        const uint32_t ask = work.khz();
        return ask / 1000u + (ask % 1000u != 0);
    }
};
} // namespace opd2515_coord
