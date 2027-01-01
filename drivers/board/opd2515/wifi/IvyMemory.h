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
        if (bool(aux) != bool(firmwareCaps & 4)) return false;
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

// OPPO configs/wcn7750_defconfig:81,151,162,889 and Kbuild:3835,4072,4237, without overrides.
// ce_assignment.h:70–93,2015–2082. No fastpath or packet log. CE4 has a host interrupt even though
// the target's own CE4 disables interrupts. CE7 receives diagnostic data.
struct Pipe {
    uint32_t entries, limit;
    bool receive, interrupt;
    bool delegated = false;
    // ce_main.c:2078–2106,4022,5817–5824. SRNG reserves one additional RX slot.
    constexpr uint32_t buffers() const {
        if (!entries || (delegated && !receive)) return 0;
        return entries - (receive ? 2 : 1);
    }
};
inline constexpr Pipe pipes[] = {{16, 2048, false, true}, {512, 2048, true, true}, {256, 3520, true, true},
                                 {32, 3520, false, true}, {256, 256, false, true}, {}, {}, {32, 2048, true, true}};
constexpr unsigned pipeCount = sizeof pipes / sizeof pipes[0];

// ICNSS2 qmi.c:894–902, ce_main.c:1251–1299,5281–5305. When the firmware advertises direct
// link, LPASS owns CE0/5. The host only prepares the rings and the CE5 receive buffers here.
constexpr Pipe hostPipe(unsigned i, bool direct) {
    if (direct && i == 0) return {32, 2048, false, false, true};
    if (direct && i == 5) return {32, 256, true, false, true};
    return i < pipeCount ? pipes[i] : Pipe{};
}

constexpr unsigned controlPipe(bool direct) { return direct ? 4 : 0; }

class Memory {
public:
    struct Channel {
        sm8750wifi::CeRing queue, status;
        Pipe shape;
        uint32_t first, oldest;  // contiguous pool base and oldest in-flight buffer within it
        uint64_t msi;
        uint32_t data;
    };

    // Both the storage and this object live off stack. The caller owns the backing exclusively and keeps
    // it alive for the lifetime of this object. Discard even partially cleared backing on failure.
    Memory(uint8_t *storage, size_t capacity, Windows windows)
        : caps(windows.firmwareCaps), phy(windows.phy), aux(windows.aux) {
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
    bool matches(uint64_t mask, uint64_t primary, uint64_t auxiliary) const {
        return used && caps == mask && phy == primary && aux == auxiliary;
    }
    bool direct() const { return used && channels[0].shape.delegated; }
    const Channel *channel(unsigned i) const {
        return used && i < pipeCount && channels[i].shape.entries ? &channels[i] : nullptr;
    }
    const sm8750wifi::CeBuffer *buffer(unsigned i, unsigned n) const {
        return channel(i) && n < channels[i].shape.buffers() ? &payload[channels[i].first + n] : nullptr;
    }

private:
    friend class Queues;
    static constexpr unsigned buffers = [] {
        unsigned normal = 0, direct = 0;
        for (unsigned i = 0; i < pipeCount; ++i) {
            normal += hostPipe(i, false).buffers();
            direct += hostPipe(i, true).buffers();
        }
        return normal > direct ? normal : direct;
    }();
    Channel channels[pipeCount]{};
    sm8750wifi::CeBuffer payload[buffers]{};
    const uint64_t caps, phy, aux;
    uint32_t used = 0;

    bool prepare(sm8750wifi::Arena &arena, const Windows &windows) {
        using namespace sm8750wifi;
        // hal_srng.c:1331–1341,1865–1866,1915–1916. Pointers are indexed by hardware ring ID.
        constexpr uint32_t words = kRingIdCe0DstStatus + pipeCount;
        uint64_t pointersBus;
        auto *pointers = arenaAlloc(arena, words * 4, &pointersBus);
        if (!pointers) return false;
        auto ring = [&](CeRing &r, uint32_t entries, uint32_t width, uint32_t r0, uint32_t r2, uint32_t id) {
            uint32_t index = id;
            return id < words && cedetail::planRing(r, arena, entries, width, r0, r2, id, pointers, pointersBus, index);
        };
        uint32_t allocated = 0;
        for (unsigned i = 0; i < pipeCount; ++i) {
            auto &ch = channels[i];
            ch.shape = hostPipe(i, windows.firmwareCaps & 2);
            const Pipe &p = ch.shape;
            if (!p.entries) continue;
            const uint32_t unit = (p.receive ? kUnitCe0Dst : kUnitCe0Src) + i * kCeUnitStride;
            // hal_srng.c:142–168 computes start + number. Thus CE7 uses pointer 88,
            // despite the unused named value 89 in hal_internal.h:259. Status uses 107.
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
            // ce_main.c:4271–4322. Simulate packed direct-link buffers on 4 KiB pages.
            // No LPASS page addresses are exported and the local sender never acquires CE0.
            uint64_t packedBus = 0;
            uint8_t *packed = nullptr;
            if (p.delegated && p.receive) {
                const auto bytes = Windows::rounded(p.buffers() * p.limit);
                packed = arenaAlloc(arena, uint32_t(bytes), &packedBus);
                if (!packed) return false;
            }
            for (unsigned j = 0; j < p.buffers(); ++j) {
                auto &b = payload[allocated++];
                if (packed) {
                    b.va = packed + j * p.limit;
                    b.bus = packedBus + j * p.limit;
                } else b.va = arenaAlloc(arena, p.limit, &b.bus);
                if (!b.va) return false;
                b.bytes = p.limit;
            }
        }
        return true;
    }
};

}  // namespace ivy::wlan
