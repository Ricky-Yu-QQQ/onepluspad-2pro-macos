/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Literal v12 layout with the same item number on the two private edges. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "QcomSmem.h"
#include "AdspHealth.h"

enum { A = 0x1000, B = 0x2000, Toc = 0x3000, Info = Toc + 32 + 2 * 48 };
static uint32_t ram[0x4000 / 4];
static QcomSmem mem = {(uint8_t *)ram, sizeof ram};
static QcomSmemPartition part;
static uint32_t at, bytes;
#define WORD(index) ram[(index)/4]

static void edge(uint32_t pos, uint32_t addr, uint32_t peer)
{
    WORD(pos) = addr;
    WORD(pos + 4) = 0x1000;
    WORD(pos + 12) = peer << 16;
    WORD(pos + 16) = 64;
    WORD(addr) = 0x54525024;
    WORD(addr + 4) = peer << 16;
    WORD(addr + 8) = 0x1000;
    WORD(addr + 12) = 32;
    WORD(addr + 16) = 0x1000;
}

static void init(void)
{
    memset(ram, 0, sizeof ram);
    WORD(Toc) = 0x434f5424;
    WORD(Toc + 4) = 1;
    WORD(Toc + 8) = 2;
    WORD(Info) = 0x49494953;
    WORD(Info + 16) = 618;
    edge(Toc + 32, A, 2);
    edge(Toc + 80, B, 19);
    assert(!qcom_smem_partition(&mem, 0, 19, &part));
    assert(part.offset == B);
}

static void unchanged(uint16_t id, uint32_t n, int expected)
{
    uint32_t before[sizeof ram / 4];
    memcpy(before, ram, sizeof ram);
    assert(qcom_smem_alloc(&mem, &part, id, n) == expected);
    assert(!memcmp(before, ram, sizeof ram));
}

/* A quiet survey can precede the peer's first publication. Recheck at
 * allocation time. A rejected peer must leave the entire SMEM intact. */
static void late_peer(void)
{
    enum { Absent, Blank, Ready, Duplicate, NoSlave, CountsOnly, Short, Quiet, Version2, BadTail };
    for (int input = Absent; input <= BadTail; ++input) {
        init();
        assert(!qcom_smem_partition(&mem, 0, 2, &part));
        QcomSmp2p ap = {0}, peer = {0}, view = {0};
        int32_t bits = -1;
        assert(!adsp_boot_input(&mem, &part, &view, &bits) && !view.in);
        volatile uint32_t *in = NULL;
        if (input == BadTail) {
            WORD(A + 12) = 33;
        } else if (input != Absent) {
            const unsigned n = input == Short ? 20 : 340;
            assert(!qcom_smem_alloc(&mem, &part, 443, n));
            in = qcom_smem_words(&mem, &part, 443, n);
            assert(in);
            if (input == CountsOnly) {
                in[3] = 1;
            } else if (input != Blank && input != Short) {
                assert(!qcom_smp2p_init_out(&peer, in, 2, 0, NULL));
                if (input != NoSlave) assert(!qcom_smp2p_add_entry(&peer, "slave-kernel"));
                if (input == Ready) in[9] = 2;
                if (input == Duplicate) assert(qcom_smp2p_add_entry(&peer, "slave-kernel") == 1);
                if (input == Version2) in[1] = 2;
            }
        }
        int allowed = input == Absent || input == Blank || input == Quiet;
#if defined(XNU_SOC_SM8845)
        allowed |= input == Version2;
#endif
        uint32_t before[sizeof ram / 4];
        memcpy(before, ram, sizeof ram);
        int rc = adsp_prepare_master(&mem, &part, &ap, &bits);
        if (!allowed) {
            assert(rc && !ap.out && !memcmp(before, ram, sizeof ram));
            if (input == Ready) assert(bits == 2);
            continue;
        }
        assert(!rc && ap.in == in && ap.out && ap.out == qcom_smem_words(&mem, &part, 429, 340));
        assert(ap.out[0] == QCOM_SMP2P_MAGIC && (ap.out[1] & 0xff) == (input == Version2 ? 2u : 1u));
        peer.in = ap.out;
        assert(qcom_smp2p_find_in(&peer, "master-kernel") == 0);
    }
}

int main(void)
{
    late_peer();
    init();
    WORD(Toc + 36) = 0x1004;
    unchanged(616, 340, QcomSmemBadPartition);
    WORD(Toc + 36) = UINT32_MAX;
    unchanged(616, 340, QcomSmemBadPartition);
    WORD(Toc + 36) = 0x1000;
    WORD(Toc + 44) = 19;
    unchanged(616, 340, QcomSmemBadPartition);
    WORD(Toc + 44) = 19u << 16;
    WORD(Toc + 32) = B;
    unchanged(616, 340, QcomSmemBadPartition);
    init();
    unchanged(7, 4, QcomSmemCorrupt);
    unchanged(616, 0, QcomSmemNoSpace);
    unchanged(616, UINT32_MAX, QcomSmemNoSpace);
    unchanged(616, UINT32_MAX - 7, QcomSmemNoSpace);
    unchanged(618, 4, QcomSmemCorrupt);
    WORD(Info + 16) = 0xdead0000u | 617;
    unchanged(617, 4, QcomSmemCorrupt);
    WORD(Info) = 0;
    unchanged(512, 4, QcomSmemCorrupt);
    assert(qcom_smem_find(&mem, &part, 511, &at, &bytes) == QcomSmemMissing);
    WORD(Toc + 8) = 85;
    unchanged(616, 4, QcomSmemNoTable);
    WORD(Toc + 8) = 84;
    WORD(0x3fe0) = 0x49494953;
    WORD(0x3ff0) = 618;
    assert(!qcom_smem_alloc(&mem, &part, 617, 340));
    assert(!qcom_smem_find(&mem, &part, 617, &at, &bytes));
    assert(at == B + 48 && bytes == 340 && WORD(B + 12) == 32 + 16 + 344 && WORD(A + 12) == 32);
    unchanged(617, 340, QcomSmemExists);
    QcomSmemPartition other;
    assert(!qcom_smem_partition(&mem, 2, 0, &other));
    assert(qcom_smem_find(&mem, &other, 617, &at, &bytes) == QcomSmemMissing);

    /* Changed after selection. Never trust an old free mark or reuse malformed storage. */
    WORD(B + 40) = 344;
    unchanged(616, 4, QcomSmemCorrupt);
    WORD(B + 40) = 0;
    WORD(B + 36) = UINT32_MAX;
    unchanged(616, 4, QcomSmemCorrupt);
    WORD(B + 12) = 0x1004;
    unchanged(616, 4, QcomSmemBadPartition);
    WORD(B + 12) = 32;
    WORD(B + 16) = 0x2000;
    unchanged(616, 4, QcomSmemBadPartition);
    WORD(B + 4) = 22u << 16;
    unchanged(616, 4, QcomSmemBadPartition);

    init();
    const unsigned tail = B + 0x1000 - 64;
    WORD(B + 16) = 0x1000 - 64 - 344;
    WORD(tail) = 617u << 16 | 0xa5a5;
    WORD(tail + 4) = 344;
    WORD(tail + 8) = 4;
    assert(!qcom_smem_find(&mem, &part, 617, &at, &bytes));
    assert(at == tail - 344 && bytes == 340);
    assert(qcom_smem_words(&mem, &part, 617, 340) == &WORD(tail - 344));
    assert(!qcom_smem_words(&mem, &part, 617, 344));
    assert(!qcom_smem_words(&mem, &part, 617, 336));
    assert(!qcom_smem_words(&mem, &part, 616, 340));
    unchanged(617, 340, QcomSmemExists);
    WORD(tail + 8) = 344;
    unchanged(616, 340, QcomSmemCorrupt);
    WORD(tail + 8) = 4;
    WORD(tail + 4) = 348;
    unchanged(616, 340, QcomSmemCorrupt);
    assert(qcom_smem_find(&mem, &part, 617, &at, &bytes) == QcomSmemCorrupt);
    WORD(tail + 4) = 344;
    assert(!qcom_smem_alloc(&mem, &part, 616, 340));
    assert(!qcom_smem_find(&mem, &part, 616, &at, &bytes) && bytes == 340 && at == B + 48);
    assert(qcom_smem_words(&mem, &part, 616, 340) == &WORD(at));
    WORD(B + 40) = 8;  /* 336 usable bytes despite a matching item ID */
    unchanged(616, 340, QcomSmemExists);
    assert(!qcom_smem_words(&mem, &part, 616, 340));
    WORD(B + 16) = 0x1000 - 32;
    unchanged(444, 8, QcomSmemCorrupt);
    return 0;
}
