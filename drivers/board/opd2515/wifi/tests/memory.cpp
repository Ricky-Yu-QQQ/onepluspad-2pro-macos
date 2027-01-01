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
    assert(m->bytesUsed() && !m->channel(5) && !m->buffer(5, 0));
    uint32_t expected = 0, count = 0;
    auto area = [&](uint64_t base, uint8_t *va, uint32_t bytes, uint32_t alignment) {
        uint64_t aligned = (w.ce + expected + alignment - 1) / alignment * alignment;
        assert(aligned == base && va == start + (base - w.ce));
        for (; expected < base - w.ce; ++expected) assert(start[expected] == 0xaa);
        for (unsigned j = 0; j < bytes; ++j) assert(!start[expected++]);
    };
    area(w.ce, start, 412, 512);
    auto check = [&](const sm8750wifi::CeRing &r, unsigned id, unsigned n, unsigned words, uint32_t r0, uint32_t r2) {
        assert(r.r0 == r0 && r.r2 == r2 && r.entries == n && r.words == words && r.ringId == id);
        assert(!r.ours && !r.taken && r.theirsBus == w.ce + 4 * id);
        assert(reinterpret_cast<const volatile uint8_t *>(r.theirs) == start + 4 * id && !*r.theirs);
        area(r.bus, r.va, 4 * n * words, 4 * n * words);
    };
    const uint32_t entries[] = {16, 512, 256, 32, 256};
    const uint32_t available[] = {15, 510, 254, 31, 255};
    const uint32_t bytes[] = {2048, 2048, 3520, 3520, 256};
    const uint32_t id[] = {64, 82, 83, 67, 68};
    const uint32_t unit[] = {0x1b80000, 0x1b83000, 0x1b85000, 0x1b86000, 0x1b88000};
    for (unsigned i = 0; i < 5; ++i) {
        auto *ch = m->channel(i);
        assert(ch && ch->first == count);
        bool rx = i == 1 || i == 2;
        check(ch->queue, id[i], entries[i], rx ? 2 : 4, unit[i], unit[i] + 1024);
        if (rx) check(ch->status, 100 + i, entries[i], 4, unit[i] + 88, unit[i] + 1032);
        else assert(!ch->status.va && !ch->status.theirs);
        assert(ch->msi == (i == 4 ? 0 : w.msiBase + 64));
        assert(ch->data == (i == 4 ? 0 : 928 + i));
        for (unsigned j = 0; j < available[i]; ++j) {
            auto *b = m->buffer(i, j);
            assert(b && !b->busy && !b->length && b->bytes == bytes[i]);
            area(b->bus, b->va, bytes[i], bytes[i] == 3520 ? 4096 : bytes[i]);
            ++count;
        }
        assert(!m->buffer(i, available[i]) && !m->buffer(i, ~0u));
    }
    assert(expected == m->bytesUsed() && count == 1065);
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
    bad(w);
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
    w.resourceRequest = 4096;
    w.ce += 4096;
    w.firmwareCaps = w.aux = 0;
    inventory(w);
    negative();
}
