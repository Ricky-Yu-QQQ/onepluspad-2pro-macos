// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IvyMemory.h"
#include <cassert>
#include <cstring>
#include <memory>

using namespace ivy::wlan;
static constexpr uint32_t size = 3 * 1024 * 1024;
alignas(64) static uint8_t storage[size + 16];
static constexpr Windows sample{0xb0200000, 0xb1000000, 0xb1046000, 0xb01fb000, 16384, 4};

static void inventory(Windows w) {
    memset(storage, 0xaa, sizeof storage);
    auto *start = storage + 8;
    auto m = std::make_unique<Memory>(start, size, w);
    const bool direct = w.firmwareCaps & 2;
    assert(m->bytesUsed() && m->direct() == direct && !m->channel(8) && !m->buffer(8, 0));
    uint32_t expected = 0, count = 0;
    auto area = [&](uint64_t base, uint8_t *va, uint32_t bytes, uint32_t alignment) {
        uint64_t aligned = (w.ce + expected + alignment - 1) / alignment * alignment;
        assert(aligned == base && va == start + (base - w.ce));
        for (; expected < base - w.ce; ++expected) assert(start[expected] == 0xaa);
        for (unsigned j = 0; j < bytes; ++j) assert(!start[expected++]);
    };
    area(w.ce, start, 432, 512);
    auto check = [&](const sm8750wifi::CeRing &r, unsigned id, unsigned n, unsigned words, uint32_t r0, uint32_t r2) {
        assert(r.r0 == r0 && r.r2 == r2 && r.entries == n && r.words == words && r.ringId == id);
        assert(!r.ours && !r.taken && r.theirsBus == w.ce + 4 * id);
        assert(reinterpret_cast<const volatile uint8_t *>(r.theirs) == start + 4 * id && !*r.theirs);
        area(r.bus, r.va, 4 * n * words, 4 * n * words);
    };
    const uint32_t entries[] = {direct ? 32u : 16u, 512, 256, 32, 256, direct ? 32u : 0u, 0, 32};
    const uint32_t available[] = {direct ? 0u : 15u, 510, 254, 31, 255, direct ? 30u : 0u, 0, 30};
    const uint32_t bytes[] = {2048, 2048, 3520, 3520, 256, 256, 0, 2048};
    const uint32_t id[] = {64, 82, 83, 67, 68, 86, 0, 88};
    const uint32_t unit[] = {0x1b80000, 0x1b83000, 0x1b85000, 0x1b86000, 0x1b88000, 0x1b8b000, 0, 0x1b8f000};
    for (unsigned i = 0; i < 8; ++i) {
        auto *ch = m->channel(i);
        if (!entries[i]) {
            assert(!ch && !m->buffer(i, 0));
            continue;
        }
        assert(ch && ch->first == count);
        bool rx = i == 1 || i == 2 || i == 5 || i == 7;
        bool delegated = direct && (i == 0 || i == 5);
        assert(ch->shape.delegated == delegated && ch->shape.interrupt == !delegated);
        assert(ch->shape.entries == entries[i] && ch->shape.limit == bytes[i]);
        check(ch->queue, id[i], entries[i], rx ? 2 : 4, unit[i], unit[i] + 1024);
        if (rx) check(ch->status, 100 + i, entries[i], 4, unit[i] + 88, unit[i] + 1032);
        else assert(!ch->status.va && !ch->status.theirs);
        assert(ch->msi == (delegated ? 0 : w.msiBase + 64));
        assert(ch->data == (delegated ? 0 : 928 + i));
        for (unsigned j = 0; j < available[i]; ++j) {
            auto *b = m->buffer(i, j);
            assert(b && !b->busy && !b->length && b->bytes == bytes[i]);
            if (i == 5) {
                if (!j) area(b->bus, b->va, 8192, 8192);
                const auto *first = m->buffer(5, 0);
                assert(b->bus == first->bus + 256 * j && b->va == first->va + 256 * j);
            } else area(b->bus, b->va, bytes[i], bytes[i] == 3520 ? 4096 : bytes[i]);
            ++count;
        }
        assert(!m->buffer(i, available[i]) && !m->buffer(i, ~0u));
    }
    assert(expected == m->bytesUsed() && count == (direct ? 1110 : 1095));
    for (unsigned i = 0; i < 8; ++i) assert(storage[i] == 0xaa && start[size + i] == 0xaa);
    const size_t need = (expected + 4095) & ~4095u;
    m.reset();
    memset(start, 0xcc, size);
    m = std::make_unique<Memory>(start, need - 4096, w);
    assert(!m->bytesUsed() && !m->channel(0) && !m->buffer(0, 0));
    for (unsigned i = need - 4096; i < need; ++i) assert(start[i] == 0xcc);
    m.reset();
    m = std::make_unique<Memory>(start, need, w);
    assert(m->bytesUsed() == expected && start[need] == 0xcc);
}

static void negative() {
    auto bad = [](Windows w, size_t n = size) {
        storage[0] = 0xea;
        auto m = std::make_unique<Memory>(storage, n, w);
        assert(!m->bytesUsed() && !m->channel(0) && !m->buffer(0, 0) && storage[0] == 0xea);
    };
    auto w = sample;
    assert(w.valid(size));
    bad(w, 0);
    bad(w, 1);
    bad(w, size - 1);
    bad(w, UINT64_MAX - 4095);
    for (auto member : {&Windows::ce, &Windows::phy, &Windows::aux, &Windows::msiBase}) {
        for (auto invalid : {0xaffff000ull, 0xc0000000ull, 0xbffff000ull, 0xfffffffffffff000ull, static_cast<unsigned long long>(w.*member) + 1ull}) {
            w.*member = invalid;
            bad(w);
        }
        w = sample;
        for (auto other : {&Windows::ce, &Windows::phy, &Windows::aux, &Windows::msiBase}) {
            if (member == other) continue;
            w.*member = sample.*other;
            bad(w);
        }
        w = sample;
    }
    w.firmwareCaps = 6;
    assert(w.valid(size));
    w.firmwareCaps = 0;
    bad(w);
    w.aux = 0;
    assert(w.valid(size));
    w.firmwareCaps = 4;
    bad(w);
    w = sample;
    w.aux -= 4096;
    bad(w);
    w.aux = 0xc0000000 - 0xe000;
    assert(w.valid(size));
    w.aux += 4096;
    bad(w);
    w = sample;
    w.msiBase += 4096;
    bad(w);  // includes the last translated page for the unaligned MSI resource
    w.resourceRequest = 8192;
    bad(w);
    w.resourceRequest = 4096;
    w.msiBase = w.ce - 8192;
    assert(w.valid(size));
    w.msiBase += 4096;
    bad(w);
    w.msiBase = 0xb0000000;
    assert(w.valid(size));
    auto none = std::make_unique<Memory>(nullptr, size, w);
    auto unaligned = std::make_unique<Memory>(storage + 1, size, w);
    assert(!none->bytesUsed() && !unaligned->channel(0));
}

int main() {
    for (unsigned i = 0; i < 33; ++i) {
        Vector v = vectorAt(i);
        if (i >= 28) assert(v.state == Vector::Unassigned && !v.intid && !v.data);
        else {
            assert(v.state == (i < 26 ? Vector::Match : Vector::Conflict));
            assert(v.data == 928 + i && v.intid == 928 + i + (i >= 26));
        }
    }
    assert(vectorAt(~0u).state == Vector::Unassigned);
    inventory(sample);
    auto w = sample;
    w.firmwareCaps = 6;
    inventory(w);
    w.resourceRequest = 4096;
    w.ce += 4096;
    w.firmwareCaps = w.aux = 0;
    inventory(w);
    w.firmwareCaps = 2;
    inventory(w);
    negative();
}
