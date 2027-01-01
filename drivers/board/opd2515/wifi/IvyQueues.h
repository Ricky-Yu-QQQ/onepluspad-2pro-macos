// SPDX-License-Identifier: BSD-2-Clause-Patent
// Single, serialized owner for normal WCN7750 CE replay. No active DMA, cache or doorbell operations.
#pragma once
#include "IvyMemory.h"

namespace ivy::wlan {

// Done counts bytes submitted or received, or buffers reaped. Wait leaves the slot with its current
// owner. Invalid includes a malformed peer transcript, which the caller must discard.
struct Transfer {
    enum State { Done, Wait, Short, Invalid } state;
    uint32_t count;
};

class Queues {
    using Ring = sm8750wifi::CeRing;
    using Buffer = sm8750wifi::CeBuffer;
    Memory memory;

    static uint32_t distance(const Ring &r, uint32_t start, uint32_t end) {
        return (end + r.entries - start) % r.entries;
    }

    // Both sides publish offsets in words. Never round a malformed pointer into the ring. As with any
    // modulo cursor, an in-range stale value cannot be distinguished from the same value after wrap.
    static bool advanced(const Ring &r, uint32_t from, uint32_t max, uint32_t &count) {
        const uint32_t word = *r.theirs;
        if (word >= r.entries * r.words || word % r.words) return false;
        count = distance(r, from, sm8750wifi::cedetail::slotOf(r, word));
        return count <= max;
    }

    static uint8_t *current(const Ring &r) { return r.va + 4 * sm8750wifi::cedetail::pointerOf(r, r.ours); }
    static uint32_t next(uint32_t i, uint32_t n) { return (i + 1) % n; }

    // ce_main.c:2242–2248 and ce_service_srng.c:75–80,206–224,372. Descriptor ID stays zero on
    // these rings. The ring's hardware ID still selects a distinct pointer word in IvyMemory.
    static void post(Ring &dst, Buffer &buffer) {
        sm8750wifi::cedetail::destination(current(dst), buffer.bus, 0);
        buffer.busy = true;
        dst.ours = next(dst.ours, dst.entries);
    }

public:
    // The same ownership and lifetime as Memory. Input and output spans must be independent of this
    // object and all backing memory. Between calls the peer writes only its words, RX data and status.
    Queues(uint8_t *storage, size_t capacity, Windows windows) : memory(storage, capacity, windows) {
        if (!memory.bytesUsed()) return;
        for (unsigned i = 0; i < pipeCount; ++i) {
            auto &ch = memory.channels[i];
            if (!ch.shape.receive) continue;
            for (uint32_t b = 0; b < ch.shape.buffers(); ++b) post(ch.queue, memory.payload[ch.first + b]);
        }
    }
    const Memory &layout() const { return memory; }
    bool local(unsigned i) const {
        const auto *ch = memory.channel(i);
        return ch && !ch->shape.delegated;
    }

    Transfer send(unsigned i, const uint8_t *bytes, uint32_t length, uint16_t meta) {
        if (!bytes) return {Transfer::Invalid, 0};
        return submit(i, length, meta, [&](uint8_t *out) {
            for (uint32_t j = 0; j < length; ++j) out[j] = bytes[j];
            return true;
        });
    }

    // Build only once a descriptor and its buffer are available. The non-reentrant writer fills exactly
    // length bytes or reports a wait without spending credits. It must not retain the destination.
    template <class Fill>
    Transfer submit(unsigned i, uint32_t length, uint16_t meta, Fill fill) {
        if (!local(i) || pipes[i].receive || !length || length > pipes[i].limit)
            return {Transfer::Invalid, 0};
        auto &ch = memory.channels[i];
        Ring &src = ch.queue;
        const uint32_t used = distance(src, src.taken, src.ours);
        const uint32_t capacity = ch.shape.buffers();
        if (used == capacity) return {Transfer::Wait, 0};
        // The N-1 buffers wrap independently of the N descriptors. The producer follows the oldest
        // unreaped buffer by exactly the number of outstanding sends, even across a partial reap.
        Buffer &out = memory.payload[ch.first + (ch.oldest + used) % capacity];
        if (!fill(out.va)) return {Transfer::Wait, 0};
        out.length = length;
        out.busy = true;
        sm8750wifi::cedetail::source(current(src), out.bus, length, meta, 0);
        src.ours = next(src.ours, src.entries);
        return {Transfer::Done, length};
    }

    // ce_service_srng.c:584–638. Linear transfers complete in source order.
    Transfer reap(unsigned i) {
        if (!local(i) || pipes[i].receive) return {Transfer::Invalid, 0};
        auto &ch = memory.channels[i];
        Ring &src = ch.queue;
        uint32_t n;
        if (!advanced(src, src.taken, distance(src, src.taken, src.ours), n)) return {Transfer::Invalid, 0};
        for (uint32_t j = 0; j < n; ++j) {
            Buffer &out = memory.payload[ch.first + ch.oldest];
            out.busy = false;
            out.length = 0;
            ch.oldest = next(ch.oldest, ch.shape.buffers());
            src.taken = next(src.taken, src.entries);
        }
        return {n ? Transfer::Done : Transfer::Wait, n};
    }

    Transfer receive(unsigned i, uint8_t *out, uint32_t capacity) {
        using namespace sm8750wifi::cedetail;
        if (!local(i) || !pipes[i].receive || !out) return {Transfer::Invalid, 0};
        auto &ch = memory.channels[i];
        Ring &dst = ch.queue, &status = ch.status;
        const uint32_t posted = ch.shape.buffers();
        uint32_t consumed, filled;
        // ce_service_srng.c:355–365,462–530. Consume and repost as a pair. Wait for the destination
        // TP as well as the status HP. Only N-2 buffers are out, so one confirmed consumption suffices.
        if (!advanced(dst, dst.taken, posted, consumed) || !advanced(status, status.ours, posted, filled))
            return {Transfer::Invalid, 0};
        if (!consumed || !filled) return {Transfer::Wait, 0};
        auto *entry = current(status);
        const uint32_t flags = get32(entry), length = statusLength(flags);
        if (!length) return {Transfer::Wait, 0};  // the HP can become visible before the length
        // WCN7750 ce_stat_desc.h:23–38. No byte swapping or gather. Match by order, never by
        // metadata (which differs between ce_internal.h and this hardware format) or a DMA address.
        Buffer &in = memory.payload[ch.first + ch.oldest];
        constexpr uint32_t swappedOrGathered = 7u << 9;
        if (length > in.bytes || (flags & swappedOrGathered)) return {Transfer::Invalid, 0};
        if (length > capacity) return {Transfer::Short, length};
        for (uint32_t j = 0; j < length; ++j) out[j] = in.va[j];
        put32(entry, 0);
        status.ours = next(status.ours, status.entries);
        dst.taken = next(dst.taken, dst.entries);
        ch.oldest = next(ch.oldest, posted);
        post(dst, in);
        return {Transfer::Done, length};
    }
};

}  // namespace ivy::wlan
