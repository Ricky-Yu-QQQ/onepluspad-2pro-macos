// SPDX-License-Identifier: BSD-2-Clause-Patent
// This translation unit deliberately has no board-generated header or PCIe transport in its include path.
#include "WifiCeRing.h"
#include <cassert>
#include <cstring>

using namespace sm8750wifi;
using namespace sm8750wifi::cedetail;

int main() {
    // OPPO WCN7750 ce_assignment.h:2051–2063, ce_api.h:524–535 and hal_wcn7750.c:2855–2921.
    // Three independent descriptor rings and one sample WMI payload buffer.
    alignas(64) uint8_t memory[8192 + 3520 + 8];
    memset(memory, 0xa5, sizeof memory);
    constexpr uint64_t base = 0xb0600000;
    Arena a;
    arenaInit(a, memory, base, sizeof memory - 8);
    uint64_t pbus = 0;
    auto *p = arenaAlloc(a, 12, &pbus);
    assert(p == memory && pbus == base);
    for (unsigned i = 0; i < 12; ++i) assert(!p[i]);
    uint32_t index = 0;
    CeRing tx{}, rx{}, status{};
    constexpr auto src = kUnitCe0Src + 3 * kCeUnitStride;
    constexpr auto dst = kUnitCe0Dst + 2 * kCeUnitStride;
    assert(planRing(tx, a, 32, kCeSrcDescWords, src, src + kCeR2Hp, kRingIdCe0Src + 3, p, pbus, index));
    assert(planRing(rx, a, 256, kCeDstDescWords, dst, dst + kCeR2Hp, kRingIdCe0Dst + 2, p, pbus, index));
    assert(planRing(status, a, 256, kCeStatusDescWords, dst + kCeStatusRingBase, dst + kCeStatusR2Hp,
                    kRingIdCe0DstStatus + 2, p, pbus, index));
    assert(index == 3 && a.used == 8192);
    assert(tx.r0 == 0x1b86000 && tx.r2 == 0x1b86400 && tx.ringId == 67);
    assert(rx.r0 == 0x1b85000 && rx.r2 == 0x1b85400 && rx.ringId == 83);
    assert(status.r0 == 0x1b85058 && status.r2 == 0x1b85408 && status.ringId == 102);
    auto check = [&](CeRing &r, unsigned start, unsigned bytes, unsigned word) {
        assert(r.bus == base + start && r.va == memory + start && r.entries * r.words * 4 == bytes);
        assert(r.theirsBus == base + word * 4 && reinterpret_cast<volatile uint8_t *>(r.theirs) == memory + word * 4);
        assert(!*r.theirs && !r.ours && !r.taken);
        for (unsigned i = 0; i < bytes; ++i) assert(!r.va[i]);
        for (unsigned i = 0; i < 2 * r.entries; ++i) {
            assert(pointerOf(r, i) == i * r.words);
            assert(slotOf(r, i * r.words) == i % r.entries);
        }
    };
    check(tx, 512, 512, 0);
    check(rx, 2048, 2048, 1);
    check(status, 4096, 4096, 2);
    assert(memory[12] == 0xa5 && memory[2047] == 0xa5);
    CeBuffer buffer{};
    buffer.bytes = 3520;
    buffer.va = arenaAlloc(a, buffer.bytes, &buffer.bus);
    assert(buffer.va == memory + 8192 && buffer.bus == base + 8192 && a.used == a.bytes);
    assert(!buffer.va[3519] && memory[a.used] == 0xa5 && !buffer.busy);
    put32(rx.va, uint32_t(buffer.bus));
    assert(get32(rx.va) == buffer.bus && rx.va[1] == 0x20 && rx.va[3] == 0xb0);
    CeRing extra{};
    assert(!planRing(extra, a, 1, 4, src, 0, 0, p, pbus, index));
    assert(a.allocations == 5 && a.failures == 1 && index == 3 && memory[a.used] == 0xa5);
    arenaInit(a, memory, base, sizeof memory);
    assert(!planRing(extra, a, 31, 4, src, 0, 0, p, pbus, index));
    assert(!planRing(extra, a, 16384, 4, src, 0, 0, p, pbus, index));
    assert(index == 3);
    assert(!a.allocations && !a.failures && !extra.va);
}
