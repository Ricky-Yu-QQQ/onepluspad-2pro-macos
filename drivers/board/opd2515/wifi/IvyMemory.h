// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7750 CE memory for local replay. All bus addresses are proposed IOVAs, never CPU or physical pointers.
// This does not map a stream, issue a register write, route an interrupt or activate a radio.
#pragma once
#include "IvyWlfw.h"
#include "IvyWpss.h"
#include "WifiCeRing.h"

namespace ivy::wlan {

// alor-wcn7750.dtsi:77–89,106–141,243–246. ICNSS2 main.c:4303–4311,4353–4356,5837–5874.
// Only 10 CE and 18 DP vectors are assigned. DT skips SPI 922, but MSI data is contiguous
// (ce_service_srng.c:749–779 and dp_main.c:1879–1887). Report a conflict rather than publishing those routes.
struct Vector {
    enum State { Unassigned, Conflict, Match } state;
    uint32_t data, intid;
};

constexpr Vector vectorAt(unsigned i) {
    if (i >= 28) return {Vector::Unassigned, 0, 0};
    const uint32_t data = 896 + 32 + i;
    const uint32_t intid = data + (i >= 26);
    return {data == intid ? Vector::Match : Vector::Conflict, data, intid};
}

struct Windows {
    // Caller reserves disjoint ranges in the ordinary part of the 0x1400/mask 1 stream group.
    // msiBase is a simulated mapping base. The original resource is at PA 0x17010040.
    uint64_t ce, phy, aux, msiBase;
    uint32_t resourceRequest;
    uint64_t firmwareCaps;

    // Linux dma-mapping-fast.c:24–26,725–755. The resource starts 64 bytes into a 4 KiB translation.
    // Model the length of the resource request separately from the translation granule.
    static constexpr uint64_t page = 4096, msiOffset = 0x40;
    static constexpr uint64_t rounded(uint64_t size) { return (size + page - 1) & ~(page - 1); }

    bool valid(uint64_t bytes) const {
        if (!bytes || (bytes & (page - 1)) || (resourceRequest != 4096 && resourceRequest != 16384)) return false;
        // ICNSS2 qmi.c:894–902 and ce_main.c:5281–5305. Direct link needs LPASS and a different CE0/4/5 map.
        if ((firmwareCaps & 2) || bool(aux) != bool(firmwareCaps & 4)) return false;
        struct Span { uint64_t start, size; };
        const Span spans[] = {{ce, bytes}, {phy, rounded(Files::phyBytes)},
                              {msiBase, rounded(msiOffset + resourceRequest)}, {aux, rounded(Files::auxBytes)}};
        for (unsigned i = 0; i < (aux ? 4u : 3u); ++i) {
            const Span a = spans[i];
            if (a.start < iova || a.start >= ipa || a.start % page || a.size > ipa - a.start) return false;
            for (unsigned j = 0; j < i; ++j) {
                const Span b = spans[j];
                if (a.start < b.start + b.size && b.start < a.start + a.size) return false;
            }
        }
        return true;
    }
};

// ce_assignment.h:70–93,2051–2082, ce_api.h:524–535. Normal, no fastpath, packet logging, CE7 or direct link.
// The payload limit is independent of the descriptor size. CE4 has a vector assignment but no ring interrupt here.
struct Pipe {
    uint32_t entries, limit;
    bool receive, interrupt;
    // ce_main.c:2078–2106,4022,5817–5824. SRNG reserves one additional RX slot.
    constexpr uint32_t buffers() const { return entries - (receive ? 2 : 1); }
};
inline constexpr Pipe pipes[] = {{16, 2048, false, true}, {512, 2048, true, true}, {256, 3520, true, true},
                                 {32, 3520, false, true}, {256, 256, false, false}};
constexpr unsigned pipeCount = sizeof pipes / sizeof pipes[0];

class Memory {
public:
    struct Channel {
        sm8750wifi::CeRing queue, status;
        uint32_t first, oldest;  // contiguous pool base and oldest in-flight buffer within it
        uint64_t msi;
        uint32_t data;
    };

    // Both the storage and this object live off stack. The caller owns the backing exclusively and keeps
    // it alive for the lifetime of this object. Discard even partially cleared backing on failure.
    Memory(uint8_t *storage, size_t capacity, Windows windows) {
        const auto address = reinterpret_cast<uintptr_t>(storage), self = reinterpret_cast<uintptr_t>(this);
        if (!storage || (address & 7) || !windows.valid(capacity) || capacity > UINTPTR_MAX - address ||
            (address < self + sizeof *this && self < address + capacity)) return;
        sm8750wifi::Arena arena;
        sm8750wifi::arenaInit(arena, storage, windows.ce, uint32_t(capacity));
        if (prepare(arena, windows)) used = arena.used;
    }
    Memory(const Memory &) = delete;
    Memory &operator=(const Memory &) = delete;

    uint32_t bytesUsed() const { return used; }
    const Channel *channel(unsigned i) const { return used && i < pipeCount ? &channels[i] : nullptr; }
    const sm8750wifi::CeBuffer *buffer(unsigned i, unsigned n) const {
        return channel(i) && n < pipes[i].buffers() ? &payload[channels[i].first + n] : nullptr;
    }

private:
    friend class Queues;
    static constexpr unsigned buffers = [] {
        unsigned n = 0;
        for (const Pipe &p : pipes) n += p.buffers();
        return n;
    }();
    Channel channels[pipeCount]{};
    sm8750wifi::CeBuffer payload[buffers]{};
    uint32_t used = 0;

    bool prepare(sm8750wifi::Arena &arena, const Windows &windows) {
        using namespace sm8750wifi;
        // hal_srng.c:1331–1341,1865–1866,1915–1916. Pointers are indexed by hardware ring ID.
        constexpr uint32_t words = kRingIdCe0DstStatus + 2 + 1;
        uint64_t pointersBus;
        auto *pointers = arenaAlloc(arena, words * 4, &pointersBus);
        if (!pointers) return false;
        auto ring = [&](CeRing &r, uint32_t entries, uint32_t width, uint32_t r0, uint32_t r2, uint32_t id) {
            uint32_t index = id;
            return id < words && cedetail::planRing(r, arena, entries, width, r0, r2, id, pointers, pointersBus, index);
        };
        uint32_t allocated = 0;
        for (unsigned i = 0; i < pipeCount; ++i) {
            const auto &p = pipes[i];
            auto &ch = channels[i];
            const uint32_t unit = (p.receive ? kUnitCe0Dst : kUnitCe0Src) + i * kCeUnitStride;
            const uint32_t id = (p.receive ? kRingIdCe0Dst : kRingIdCe0Src) + i;
            if (!ring(ch.queue, p.entries, p.receive ? kCeDstDescWords : kCeSrcDescWords, unit, unit + kCeR2Hp, id))
                return false;
            if (p.receive && !ring(ch.status, p.entries, kCeStatusDescWords, unit + kCeStatusRingBase,
                                   unit + kCeStatusR2Hp, kRingIdCe0DstStatus + i)) return false;
            if (p.interrupt) {
                const Vector route = vectorAt(i);
                if (route.state != Vector::Match) return false;
                ch.msi = windows.msiBase + Windows::msiOffset;
                ch.data = route.data;
            }
            ch.first = allocated;
            for (unsigned j = 0; j < p.buffers(); ++j) {
                auto &b = payload[allocated++];
                b.va = arenaAlloc(arena, p.limit, &b.bus);
                if (!b.va) return false;
                b.bytes = p.limit;
            }
        }
        return true;
    }
};

}  // namespace ivy::wlan
