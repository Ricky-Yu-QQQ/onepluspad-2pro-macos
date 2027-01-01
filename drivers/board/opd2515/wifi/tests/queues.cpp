// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "IvyQueues.h"
#include <cassert>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>

using namespace ivy::wlan;
static constexpr uint32_t size = 3 * 1024 * 1024;
alignas(64) static uint8_t slab[size + 16];
static constexpr Windows sample{0xb0200000, 0xb1000000, 0xb1046000, 0xb01fb000, 16384, 4};
static_assert(!std::is_copy_constructible_v<Queues> && !std::is_move_constructible_v<Queues>);

static uint32_t word(const uint8_t *p) {
    return p[0] | unsigned(p[1]) << 8 | unsigned(p[2]) << 16 | unsigned(p[3]) << 24;
}

static void writeLength(uint8_t *p, uint32_t length) {
    p[2] = uint8_t(length);
    p[3] = uint8_t(length >> 8);
}

static void check(Transfer t, Transfer::State state, uint32_t count = 0) {
    assert(t.state == state && t.count == count);
}

static void transmit(Queues &q, unsigned i, unsigned slots, unsigned limit) {
    const auto &m = q.layout();
    const auto &r = m.channel(i)->queue;
    const unsigned capacity = slots - 1;
    uint8_t data[3522];
    assert(!r.ours && !r.taken && !*r.theirs && !m.buffer(i, capacity));
    check(q.send(i, data, 0, 1), Transfer::Invalid);
    check(q.send(i, nullptr, 1, 1), Transfer::Invalid);
    check(q.send(i, data, limit + 1, 1), Transfer::Invalid);
    check(q.receive(i, data, 1), Transfer::Invalid);
    assert(!r.ours && !m.buffer(i, 0)->busy);
    unsigned sent = 0, freed = 0;
    for (unsigned turn = 0; turn < 19; ++turn) {
        while (sent - freed < capacity) {
            const unsigned len = sent % 2 ? 1 + sent % limit : limit;
            const uint16_t meta = uint16_t(0xffffu - sent * 79);
            for (unsigned k = 0; k < sizeof data; ++k) data[k] = uint8_t(sent * 7 + k - 1);
            const auto *b = m.buffer(i, sent % capacity);
            assert(!b->busy && !b->length);
            assert(r.ours == sent % slots);
            const auto *d = r.va + (sent % slots) * 16;
            std::memset(r.va + (sent % slots) * 16, 0xab, 16);
            check(q.send(i, data + 1, len, meta), Transfer::Done, len);
            assert(word(d) == b->bus && word(d + 4) == len << 16 && word(d + 8) == meta && !word(d + 12));
            assert(b->busy && b->length == len && !std::memcmp(b->va, data + 1, len));
            ++sent;
        }
        const auto *first = m.buffer(i, freed % capacity);
        const uint8_t value = first->va[0];
        data[0] = value ^ 0xff;
        check(q.send(i, data, 1, 0), Transfer::Wait);
        check(q.reap(i), Transfer::Wait);
        assert(first->busy && first->va[0] == value && r.ours == sent % slots);
        *r.theirs = 1;
        check(q.reap(i), Transfer::Invalid);
        *r.theirs = 4 * slots;
        check(q.reap(i), Transfer::Invalid);
        const unsigned take = turn % 3 ? capacity / 2 : capacity;
        *r.theirs = ((freed + take) % slots) * 4;
        check(q.reap(i), Transfer::Done, take);
        freed += take;
        assert(!first->busy && !first->length && r.taken == freed % slots);
        *r.theirs = ((sent + 1) % slots) * 4;
        check(q.reap(i), Transfer::Invalid);
        assert(r.taken == freed % slots);
        *r.theirs = (freed % slots) * 4;
        for (unsigned n = freed; n < sent; ++n) {
            const auto *b = m.buffer(i, n % capacity);
            assert(b->busy && b->va[0] == uint8_t(n * 7));
        }
    }
}

static void receive(Queues &q, unsigned i, unsigned slots, unsigned limit) {
    const auto &m = q.layout();
    const auto &ch = *m.channel(i);
    const auto &d = ch.queue, &s = ch.status;
    const unsigned posted = slots - 2;
    uint8_t data[3522];
    assert(d.ours == posted && !d.taken && !s.ours && !m.buffer(i, posted));
    check(q.reap(i), Transfer::Invalid);
    check(q.send(i, data, 1, 1), Transfer::Invalid);
    check(q.receive(i, nullptr, limit), Transfer::Invalid);
    check(q.receive(i, data, limit), Transfer::Wait);
    for (unsigned j = 0; j < posted; ++j) {
        assert(word(d.va + j * 8) == m.buffer(i, j)->bus && !word(d.va + j * 8 + 4));
        assert(m.buffer(i, j)->busy);
    }
    for (unsigned j = 0; j < slots * 4; ++j) {
        const unsigned prev = j % slots, next = (j + 1) % slots, tail = (j + posted) % slots;
        const auto *b = m.buffer(i, j % posted);
        assert(d.ours == tail && d.taken == prev && s.ours == prev);
        auto *entry = s.va + prev * 16;
        auto *consumed = d.va + prev * 8;
        assert(!word(entry) && word(consumed) == b->bus && !word(consumed + 4));
        std::memset(consumed, 0xe1, 8);  // a peer-controlled address is never a host pointer
        std::memset(entry + 4, 0xca, 12);  // neither possible metadata word controls completion
        std::memset(data, 0xf1, sizeof data);
        for (unsigned k = 0; k < limit; ++k) b->va[k] = uint8_t(j + k);
        const unsigned len = j % 2 ? 1 + j % limit : limit;
        writeLength(entry, len);
        auto refused = [&](Transfer::State state, unsigned needed = 0) {
            check(q.receive(i, data + 1, needed ? needed - 1 : limit), state, needed);
            assert(d.ours == tail && d.taken == prev && s.ours == prev && data[1] == 0xf1);
        };
        *s.theirs = next * 4;
        refused(Transfer::Wait);
        for (auto pos : {1u, slots * 2, ((j + slots - 1) % slots) * 2}) {
            *d.theirs = pos;
            refused(Transfer::Invalid);
        }
        *d.theirs = next * 2;
        *s.theirs = prev * 4;
        refused(Transfer::Wait);
        for (auto pos : {1u, slots * 4, ((j + slots - 1) % slots) * 4}) {
            *s.theirs = pos;
            refused(Transfer::Invalid);
        }
        *s.theirs = next * 4;
        writeLength(entry, 0);
        refused(Transfer::Wait);
        writeLength(entry, limit + 1);
        refused(Transfer::Invalid);
        writeLength(entry, len);
        for (auto flag : {2u, 4u, 8u}) {
            entry[1] = uint8_t(flag);
            refused(Transfer::Invalid);
        }
        entry[1] = 1;  // a Toeplitz hash does not change the byte order
        refused(Transfer::Short, len);
        for (auto x : data) assert(x == 0xf1);
        check(q.receive(i, data + 1, len), Transfer::Done, len);
        assert(b->va[0] == uint8_t(j) && b->va[len - 1] == uint8_t(j + len - 1));
        assert(!word(entry) && data[0] == 0xf1 && data[len + 1] == 0xf1 && !std::memcmp(data + 1, b->va, len));
        assert(word(d.va + tail * 8) == b->bus && !word(d.va + tail * 8 + 4));
        assert(d.ours == (tail + 1) % slots && d.taken == next && s.ours == next);
        check(q.receive(i, data, limit), Transfer::Wait);
    }
    // A whole outstanding batch. The two remaining slots must never be interpreted as filled.
    *d.theirs = posted * 2;
    *s.theirs = posted * 4;
    for (unsigned j = 0; j < posted; ++j) writeLength(s.va + j * 16, 1);
    for (unsigned j = 0; j < posted; ++j) {
        const auto *b = m.buffer(i, (slots * 4 + j) % posted);
        b->va[0] = uint8_t(j);
        check(q.receive(i, data, 1), Transfer::Done, 1);
        assert(data[0] == uint8_t(j));
    }
    check(q.receive(i, data, 1), Transfer::Wait);
}

int main() {
    std::memset(slab, 0x93, sizeof slab);
    uint8_t byte = 0;
    {
        auto q = std::make_unique<Queues>(slab + 8, 4096, sample);
        assert(!q->layout().bytesUsed());
        check(q->send(0, &byte, 1, 0), Transfer::Invalid);
        check(q->reap(0), Transfer::Invalid);
        check(q->receive(1, &byte, 1), Transfer::Invalid);
    }
    {
        auto *aliased = ::new (slab + 8) Queues(slab + 8, size, sample);
        assert(!aliased->layout().bytesUsed());
        aliased->~Queues();
        auto *wrap = reinterpret_cast<uint8_t *>(UINTPTR_MAX - 7);
        auto invalid = std::make_unique<Queues>(wrap, size, sample);
        assert(!invalid->layout().channel(0));
    }
    auto q = std::make_unique<Queues>(slab + 8, size, sample);
    assert(q->layout().bytesUsed());
    check(q->send(5, &byte, 1, 0), Transfer::Invalid);
    check(q->reap(5), Transfer::Invalid);
    check(q->receive(5, &byte, 1), Transfer::Invalid);
    transmit(*q, 0, 16, 2048);
    transmit(*q, 3, 32, 3520);
    transmit(*q, 4, 256, 256);
    receive(*q, 1, 512, 2048);
    receive(*q, 2, 256, 3520);
    receive(*q, 7, 32, 2048);
    q.reset();
    auto direct = sample;
    direct.firmwareCaps = 6;
    q = std::make_unique<Queues>(slab + 8, size, direct);
    for (unsigned i : {0u, 5u, 6u, 8u, ~0u}) {
        assert(!q->local(i));
        check(q->send(i, &byte, 1, 0), Transfer::Invalid);
        check(q->reap(i), Transfer::Invalid);
        check(q->receive(i, &byte, 1), Transfer::Invalid);
    }
    const Memory &m = q->layout();
    assert(!m.channel(0)->queue.ours && !m.buffer(0, 0));
    const auto &d = m.channel(5)->queue;
    assert(d.ours == 30 && !d.taken);
    for (unsigned i = 0; i < 30; ++i)
        assert(word(d.va + 8 * i) == m.buffer(5, i)->bus && m.buffer(5, i)->busy);
    transmit(*q, 4, 256, 256);
    receive(*q, 7, 32, 2048);
    assert(slab[7] == 0x93 && slab[size + 8] == 0x93);
}
