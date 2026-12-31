/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "QcomSmem.h"

#define TOC_MAGIC 0x434f5424u   /* "$TOC" */
#define PART_MAGIC 0x54525024u  /* "$PRT" */
#define CANARY 0xa5a5u
#define TOC_HEADER 32u
#define TOC_ENTRY 48u
#define PART_HEADER 32u
#define ENTRY 16u

uint32_t qcom_smem_read32(const QcomSmem *smem, uint32_t offset) {return *(volatile uint32_t *)(smem->base + offset);}
void qcom_smem_write32(const QcomSmem *smem, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(smem->base + offset) = value;
#if defined(__aarch64__) && defined(KERNEL)
    __asm__ volatile("dmb oshst" ::: "memory");
#endif
}
static uint32_t rd(const QcomSmem *s, uint32_t at) {return qcom_smem_read32(s, at);}
static int fits(uint64_t at, uint64_t length, uint64_t size) {return at <= size && length <= size - at;}
static uint32_t align_up(uint32_t value, uint32_t to) {return (value + to - 1) & ~(to - 1);}

static int table(const QcomSmem *smem, uint32_t *count, uint32_t *limit)
{
    if (!smem || !smem->base || ((uintptr_t)smem->base & 3) || smem->size < 0x2000 || (smem->size & 0xfff))
        return QcomSmemNoTable;
    const uint32_t toc = smem->size - 0x1000;
    if (rd(smem, toc) != TOC_MAGIC || rd(smem, toc + 4) != 1) return QcomSmemNoTable;
    *count = rd(smem, toc + 8);
    if (*count > (0x1000 - TOC_HEADER) / TOC_ENTRY) return QcomSmemNoTable;
    /* v12 smem_info follows the table. Item IDs are strictly below num_items (Linux smem.c). */
    const uint32_t info = toc + TOC_HEADER + *count * TOC_ENTRY;
    if (!fits(info, 20, smem->size)) return QcomSmemNoTable;
    *limit = rd(smem, info) == 0x49494953u ? rd(smem, info + 16) & 0xffff : 512;  /* SIII */
    return QcomSmemOk;
}

typedef struct { uint32_t up, down; } FreeSpace;

/* Only one table entry may own a peer or any byte of its private heap. */
static int isolated(const QcomSmem *s, const QcomSmemPartition *p, uint32_t count)
{
    const uint32_t hosts = p->host0 | (uint32_t)p->host1 << 16;
    unsigned matches = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t e = s->size - 0x1000 + TOC_HEADER + i * TOC_ENTRY;
        const uint32_t off = rd(s, e), size = rd(s, e + 4), ids = rd(s, e + 12);
        if (!off || !size) continue;
        if (ids == hosts && off == p->offset && size == p->size) {
            const uint32_t line = rd(s, e + 16);
            if ((line ? line : 8u) != p->cacheline) return 0;
            ++matches;
        } else if (ids == hosts || ids == (hosts << 16 | hosts >> 16) ||
                   (off < (uint64_t)p->offset + p->size && p->offset < (uint64_t)off + size)) return 0;
    }
    return matches == 1;
}

static int bounds(const QcomSmem *s, const QcomSmemPartition *p, FreeSpace *space, uint32_t count)
{
    const uint32_t off = p->offset, size = p->size;
    if (!isolated(s, p, count) || !off || !fits(off, size, s->size - 0x1000) || size < PART_HEADER + 2 * ENTRY || (off & 7) || (size & 3) ||
        !p->cacheline || p->cacheline > size || (p->cacheline & (p->cacheline - 1))) return QcomSmemBadPartition;
    if (rd(s, off) != PART_MAGIC || rd(s, off + 4) != (p->host0 | (uint32_t)p->host1 << 16) ||
        rd(s, off + 8) != size) return QcomSmemBadPartition;
    space->up = rd(s, off + 12);
    space->down = rd(s, off + 16);
    if (space->up < PART_HEADER || space->up > space->down || space->down > size ||
        ((space->up | space->down) & 3)) return QcomSmemBadPartition;
    return QcomSmemOk;
}

int qcom_smem_partition(const QcomSmem *smem, uint16_t host, uint16_t remote, QcomSmemPartition *out)
{
    uint32_t count, limit;
    if (table(smem, &count, &limit)) return QcomSmemNoTable;
    const uint32_t toc = smem->size - 0x1000;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t e = toc + TOC_HEADER + i * TOC_ENTRY;
        const uint32_t offset = rd(smem, e), size = rd(smem, e + 4), hosts = rd(smem, e + 12), cacheline = rd(smem, e + 16);
        const uint16_t h0 = (uint16_t)hosts, h1 = (uint16_t)(hosts >> 16);
        if (!offset || !size) continue;
        if (!((h0 == host && h1 == remote) || (h0 == remote && h1 == host))) continue;
        const QcomSmemPartition candidate = {offset, size, cacheline ? cacheline : 8u, h0, h1};
        FreeSpace space;
        if (bounds(smem, &candidate, &space, count)) return QcomSmemBadPartition;
        *out = candidate;
        return QcomSmemOk;
    }
    return QcomSmemNoPartition;
}

/* Walk toward the free interval from either side. Use each volatile entry's checked values for the result. */
static int locate(const QcomSmem *s, const QcomSmemPartition *p, uint16_t item, uint32_t *offset, uint32_t *size,
                  FreeSpace *space)
{
    uint32_t count, limit;
    if (table(s, &count, &limit)) return QcomSmemNoTable;
    if (item >= limit) return QcomSmemCorrupt;
    if (bounds(s, p, space, count)) return QcomSmemBadPartition;
    const uint32_t base = p->offset;
    for (uint32_t at = PART_HEADER; at < space->up;) {
        if (!fits(at, ENTRY, space->up) || (at & 3)) return QcomSmemCorrupt;
        const uint32_t tag = rd(s, base + at), bytes = rd(s, base + at + 4), pads = rd(s, base + at + 8);
        const uint64_t data = (uint64_t)at + ENTRY + (pads >> 16);
        if ((tag & 0xffff) != CANARY || (pads & 0xffff) >= bytes || (data & 3) || !fits(data, bytes, space->up))
            return QcomSmemCorrupt;
        if ((tag >> 16) == item) {
            *offset = base + (uint32_t)data;
            *size = bytes - (pads & 0xffff);
            return QcomSmemOk;
        }
        at = (uint32_t)data + bytes;
    }
    const uint32_t header = align_up(ENTRY, p->cacheline);
    for (uint32_t end = p->size; end > space->down;) {
        if (end - space->down < header || (end & 3)) return QcomSmemCorrupt;
        const uint32_t at = end - header;
        const uint32_t tag = rd(s, base + at), bytes = rd(s, base + at + 4), pads = rd(s, base + at + 8);
        if ((tag & 0xffff) != CANARY || (pads & 0xffff) >= bytes || bytes > at - space->down || (bytes & 3))
            return QcomSmemCorrupt;
        if ((tag >> 16) == item) {
            *offset = base + at - bytes;
            *size = bytes - (pads & 0xffff);
            return QcomSmemOk;
        }
        end = at - bytes;
    }
    return QcomSmemMissing;
}

int qcom_smem_find(const QcomSmem *smem, const QcomSmemPartition *p, uint16_t item, uint32_t *offset, uint32_t *size)
{
    FreeSpace space;
    return locate(smem, p, item, offset, size, &space);
}

volatile uint32_t *qcom_smem_words(const QcomSmem *s, const QcomSmemPartition *p, uint16_t id, uint32_t bytes)
{
    uint32_t at, found;
    if (!bytes || (bytes & 3) || qcom_smem_find(s, p, id, &at, &found) || found != bytes || (at & 3)) return 0;
    return (volatile uint32_t *)(s->base + at);
}

int qcom_smem_alloc(const QcomSmem *smem, const QcomSmemPartition *p, uint16_t item, uint32_t size)
{
    if (item < 8) return QcomSmemCorrupt;   /* static items */
    FreeSpace space;
    uint32_t offset, bytes;
    const int rc = locate(smem, p, item, &offset, &bytes, &space);
    if (rc == QcomSmemOk) return QcomSmemExists;
    if (rc != QcomSmemMissing) return rc;
    const uint32_t at = space.up, aligned = align_up(size, 8);
    if (!size || aligned < size || (uint64_t)at + ENTRY + aligned > space.down) return QcomSmemNoSpace;
    qcom_smem_write32(smem, p->offset + at, CANARY | (uint32_t)item << 16);
    qcom_smem_write32(smem, p->offset + at + 4, aligned);
    qcom_smem_write32(smem, p->offset + at + 8, aligned - size);  /* padding_data, padding_header 0 */
    qcom_smem_write32(smem, p->offset + at + 12, 0);
    for (uint32_t i = 0; i < aligned; i += 4) qcom_smem_write32(smem, p->offset + at + ENTRY + i, 0);
    /* The entry is complete before the free mark moves over it. */
    qcom_smem_write32(smem, p->offset + 12, at + ENTRY + aligned);
    return QcomSmemOk;
}
