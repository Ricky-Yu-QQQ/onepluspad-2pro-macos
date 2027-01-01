/* SPDX-License-Identifier: MIT */
/* host-test: platform/sm8750/Sm8750GpuPower.c */
/* Register contract from alor-gpu.dtsi, msm-arm-smmu-alor.dtsi and gpucc-canoe.c.
 * Every offset in this test is independent of the driver's constants. */
#include "../platform/sm8750/Sm8750GpuPower.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#ifndef XNU_SOC_SM8845
#error Compile the Alor path
#endif

_Static_assert(Sm8750GpuCxStatus == 0x9094 && Sm8750GpuCxOnMask == (1u << 31), "Alor CX PWR_ON");

enum { Lock = 1u << 31, Gmu = 0x9318, Hub = 0x93f0, CfgMask = 0x10371f, Preserve = 0x80000080 };

typedef struct {
    uint32_t gcc[0x72000 / 4], cc[0xa000 / 4];
    unsigned elapsed, runs, configs, mux[2], stuck, hold, no_lock, no_power, inaccessible, freeze;
    unsigned writes, sequence, fail_at, invalid_at, invalid_offset;
} Model;
static Model model;
#define CC(x) model.cc[(x) / 4]
#define GCC(x) model.gcc[(x) / 4]

static uint32_t *reg(unsigned block, uint32_t off)
{
    assert(!(off & 3));
    if (block == Sm8750GpuGcc) {
        switch (off) {
        case 0: case 0x10: case 0x14: case 0x52000: case 0x71004: case 0x71010:
            return &GCC(off);
        default: assert(0 && "unexpected GCC access");
        }
    }
    assert(block == Sm8750GpuGpuCc);
    switch (off) {
    case 0: case 4: case 0x10: case 0x14: case 0x18: case 0x1c: case 0x20: case 0x24: case 0x28:
    case 0x7000: case 0x9004: case 0x9008: case 0x907c: case 0x9080: case 0x9084:
    case 0x9088: case 0x908c: case 0x9090: case 0x9094: case 0x90bc: case 0x90cc: case 0x90d4:
    case 0x90e4: case 0x90e8: case 0x9314: case Gmu: case Gmu + 4: case 0x93a4: case 0x93e8:
    case Hub: case Hub + 4:
        return &CC(off);
    default: assert(0 && "unexpected GPU_CC access");
    }
}

static int read32(void *cookie, unsigned block, uint32_t off, uint32_t *value)
{
    assert(cookie == &model);
    if (++model.sequence == model.fail_at) return 1;
    *value = *reg(block, off);
    if (model.sequence == model.invalid_at || (model.invalid_offset && off == model.invalid_offset)) {
        *value = UINT32_MAX;
        return 0;
    }
    if (block == Sm8750GpuGcc) {
        if (off == 0x71010) *value |= Lock | 2;  /* genuine HWCG */
    } else if (off == 0x9094 && model.inaccessible) {
        *value = ~0u;
    } else if (off == 0x90e4 && !(*value & 1)) {
        *value |= Lock;  /* CLK_OFF */
    } else if (off == model.stuck && off) {
        *value |= Lock | 2;  /* cannot treat bit 1 as HWCG on GPU_CC */
    }
    return 0;
}

static int write32(void *cookie, unsigned block, uint32_t off, uint32_t value)
{
    assert(cookie == &model);
    if (++model.sequence == model.fail_at) return 1;
    model.writes++;
    uint32_t *p = reg(block, off);
    if (block == Sm8750GpuGcc) {
        if (off == 0x52000 && !(value & 0x18000)) assert(!model.mux[1]);
        assert(off == 0x52000 || off == 0x71004 || off == 0x71010);
    } else if (off == 0x9080) {
        if ((value & 1) && !model.hold) CC(0x9094) &= ~Lock;
        if (!(value & 1) && !model.no_power) CC(0x9094) |= Lock;
    } else if (off == 0) {
        if (!(value & 1)) assert(!model.mux[0]);
        if (!(value & 4)) value &= ~Lock;
    } else if (off == 4 && value == 1) {
        assert((CC(0) & 4) && (CC(0x18) & 7) == 7);
        model.runs++;
        if (!model.no_lock) CC(0) = (CC(0) | Lock) & ~0x100u;
    } else if (off >= 0x10 && off <= 0x28) {
        assert(!(CC(0) & 1) && CC(4) == 0);
        model.configs++;
    } else if ((off == Gmu || off == Hub) && (value & 1) && model.freeze != off) {
        assert(value & 2);
        uint32_t cfg = CC(off + 4);
        assert((cfg & ~CfgMask) == Preserve);
        assert((cfg & CfgMask) == 0x100001 || (cfg & CfgMask) == (off == Gmu ? 0x100201 : 0x100505));
        model.mux[off == Hub] = (cfg >> 8) & 7;
        if (off == Gmu && model.mux[0]) assert((CC(0) & (Lock | 5)) == (Lock | 5));
        if (off == Hub && model.mux[1]) assert((GCC(0x52000) & 0x18000) == 0x18000);
        value &= ~1u;
    } else if (off == 0x90e4) {
        value &= ~Lock;
    }
    *p = value;
    return 0;
}

static int delay(void *cookie, unsigned us)
{
    assert(cookie == &model);
    if (++model.sequence == model.fail_at) return 1;
    model.elapsed += us;
    return 0;
}

static void reset(void)
{
    memset(&model, 0, sizeof(model));
    GCC(0) = Lock;
    GCC(0x10) = 0x1f;
    GCC(0x14) = 0x4000;
    GCC(0x52000) = 8;  /* another owner's vote */
    CC(Gmu + 4) = CC(Hub + 4) = Preserve;
    CC(0x907c) = CC(0x9080) = CC(0x9314) = 1;
    CC(0x9084) = 1u << 16;   /* must not stand in for GDS_HW_CTRL */
}

int main(void)
{
    const Sm8750GpuPowerIo io = {&model, read32, write32, delay};
    Sm8750GpuPowerTrace t;
    Sm8750GpuPowerDiag diag;
    uint32_t kept[Sm8750GpuKeptWords];
    const uint32_t aon[] = {0x93a4, 0x9008, 0x93e8, 0x9004, 0x90cc};
    reset();
    CC(0) = 0x100;   /* PCAL_NOT_DONE */
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerOk && t.step == Sm8750GpuStepDone);
    assert(!CC(0x907c) && !CC(0x9314) && CC(0x9080) == 0x228800);
    assert(CC(0x10) == 0x44440031 && CC(0x14) == 0x7aaa && CC(0x18) == 0x40f && CC(0x1c) == 2);
    assert(CC(0x20) == 0x25c400e7 && CC(0x24) == 0x0a8060e0 && CC(0x28) == 0xf51dea20);
    assert(model.runs == 2 && model.configs == 7);
    assert(model.mux[0] == 2 && model.mux[1] == 5);
    assert(CC(0x7000) && CC(0x90bc) && CC(0x90e4) && CC(0x90d4) && CC(0x90e8));
    unsigned on_steps = model.sequence, on_reads = t.reads;
    assert(Sm8750GpuPowerReadDiag(&io, &diag) == Sm8750GpuPowerOk);
    assert(sizeof(diag.aon) == sizeof(aon));
    for (unsigned i = 0; i < sizeof(aon) / sizeof(*aon); ++i)
        assert(Sm8750GpuDiagAonOffsets[i] == aon[i] && diag.aon[i] == 1);
    assert(Sm8750GpuPowerReadKept(&io, kept) == Sm8750GpuPowerOk && kept[0] == CC(0x10));
    model.sequence = on_steps;
    assert(Sm8750GpuPowerOff(&io, &t) == Sm8750GpuPowerOk && !t.warnings);
    assert(!model.mux[0] && !model.mux[1] && GCC(0x52000) == 8 && !(GCC(0x71010) & 1));
    assert(!CC(0x7000) && !CC(0x90bc) && !CC(0x90e4) && CC(0x90d4) && CC(0x90e8));
    assert(!(CC(0) & 5) && !CC(4) && CC(0x18) == 0x40f && (CC(0x9080) & 1));
    unsigned total_steps = model.sequence, total_writes = model.writes;
    unsigned total_reads = on_reads + t.reads;
    /* Retained PLL, then an already-running PLL. */
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerOk && model.runs == 3 && model.configs == 7);
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerOk && model.runs == 3 && model.configs == 7);
    model.hold = 1;
    assert(Sm8750GpuPowerOff(&io, &t) == Sm8750GpuPowerOk && t.warnings == Sm8750GpuOffCxStillOn);
    CC(0x18) |= 1u << 25; /* firmware controls this PLL */
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerUnexpectedState && t.offset == 0x18);
    CC(0x18) &= ~(1u << 25);
    CC(0x10) = 0x44440034;
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerUnexpectedState && model.runs == 3);
    CC(0x10) = 0x44ff0031;
    CC(0) = 0x100;
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerUnexpectedState && model.runs == 3);
    reset();
    model.no_power = 1;
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerTimeout && t.offset == 0x9094);
    reset();
    model.invalid_offset = 0x71010; /* a failed read can look like a settled HWCG vote */
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerUnexpectedState && t.offset == 0x71010);
    assert(t.value == UINT32_MAX && !(GCC(0x71010) & 1));
    reset();
    model.inaccessible = 1;
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerUnexpectedState && t.offset == 0x9094);
    reset();
    model.no_lock = 1;
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerTimeout && !model.mux[0]);
    reset();
    model.stuck = 0x90d4;
    assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerTimeout && t.offset == 0x90d4);
    assert(model.elapsed >= 200 && model.elapsed < 250);
    for (unsigned i = 0; i < 2; i++) {
        reset();
        assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerOk);
        model.freeze = i ? Hub : Gmu;
        assert(Sm8750GpuPowerOff(&io, &t) == Sm8750GpuPowerTimeout);
        assert(t.warnings == (i ? Sm8750GpuOffHubRcgNotParked : Sm8750GpuOffGmuRcgNotParked));
        assert((CC(0) & 1) && (GCC(0x52000) & 0x18000));
    }
    for (unsigned i = 1; i <= total_steps; ++i) {
        reset();
        model.fail_at = i;
        CC(0) = 0x100;
        if (i <= on_steps) {
            assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerIoError);
        } else {
            assert(Sm8750GpuPowerOn(&io, &t) == Sm8750GpuPowerOk);
            assert(Sm8750GpuPowerOff(&io, &t) == Sm8750GpuPowerIoError);
        }
        assert(model.sequence == i);
    }
    /* Also fail reads that return a word without a bus error, including
     * read-modify-writes and each poll. Only the final vote is advisory. */
    extern volatile uint32_t sm8750_gcc_vote_owner;
    unsigned invalid = 0;
    for (unsigned i = 1; i <= total_steps; ++i) {
        reset();
        CC(0) = 0x100;
        model.invalid_at = i;
        Sm8750GpuPowerStatus result = Sm8750GpuPowerOn(&io, &t);
        if (i > on_steps) {
            assert(result == Sm8750GpuPowerOk);
            result = Sm8750GpuPowerOff(&io, &t);
        }
        assert(!sm8750_gcc_vote_owner);
        if (i == total_steps) {
            assert(result == Sm8750GpuPowerOk && t.warnings == Sm8750GpuOffCxStillOn);
            assert(t.offset == 0x9094);
        } else if (result == Sm8750GpuPowerOk) {
            assert(model.sequence == (i <= on_steps ? on_steps : total_steps));
            continue; /* a write or delay */
        } else {
            assert(result == Sm8750GpuPowerUnexpectedState);
        }
        assert(model.sequence == i && t.value == UINT32_MAX);
        ++invalid;
    }
    assert(invalid == total_reads);
    printf("PASS: %u successful reads returning all ones, including final CX vote\n", invalid);
    printf("PASS: SM8845 clocks: %u injected faults (%u writes), calibration, retention, votes, mux and CX power\n",
           total_steps, total_writes);
    return 0;
}
