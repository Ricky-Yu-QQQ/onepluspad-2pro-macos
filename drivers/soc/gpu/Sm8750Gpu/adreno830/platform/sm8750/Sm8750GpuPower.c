/* SPDX-License-Identifier: MIT */
#include "Sm8750GpuPower.h"
#include <stddef.h>

/* GCC */
enum {
    GccGpll0Mode = 0x0, GccGpll0L = 0x10, GccGpll0Alpha = 0x14,
    GccClockVote = 0x52000,                 /* gcc_gpu_gpll0_clk_src BIT(15), _div_ BIT(16): HALT_DELAY */
    GccGpuCfgAhb = 0x71004,                 /* critical, set only */
    GccGpuGemnocGfx = 0x71010,              /* BRANCH_HALT_VOTED, hw clock gated */
};
/* GPU_CC */
enum {
    Pll0Mode = 0x0, Pll0Opmode = 0x4, Pll0L = 0x10, Pll0Alpha = 0x14, Pll0UserCtl = 0x18, Pll0UserCtlU = 0x1c,
    Pll0ConfigCtl = 0x20, Pll0ConfigCtlU = 0x24, Pll0ConfigCtlU1 = 0x28,
    CxBcr = 0x907c, CxGdscr = 0x9080, GmuBcr = 0x9314,
    GmuRcg = 0x9318, AhbCbcr = 0x90bc,
};

enum {
    CbcrEnable = 1u << 0, CbcrHwCtl = 1u << 1, CbcrNocFsm = 7u << 28, CbcrNocFsmOn = 2u << 28, CbcrClkOff = 1u << 31,
    PllOutctrl = 1u << 0, PllResetN = 1u << 2, PllLockDet = 1u << 31, PllStandby = 0, PllRun = 1, PllOutputs = 7,
    GdscSwCollapse = 1u << 0, GdscRetainFf = 1u << 11, GdscPowerDownComplete = 1u << 15,
    RcgUpdate = 1u << 0, RcgRootEn = 1u << 1, RcgRootOff = 1u << 31,
    RcgCfgMask = 0x10371f,                  /* SRC_DIV, SRC_SEL, MODE, HW_CLK_CTRL */
    Gpll0Votes = 0x18000,
};

#if defined(XNU_SOC_SM8845)
/* Alor gpucc-canoe.c: gpu_cc_alor_fixup overrides CONFIG_CTL_U. Its Taycan EKO_T uses
 * clk_lucid_evo_pll_configure, which packs TRION_PLL_CAL_VAL at shifts 16 and 24.
 * 19.2 MHz * (49 + 0x7aaa / 65536), then PLL0_OUT_EVEN / 2 gives 475 MHz. */
enum {
    HubRcg = 0x93f0, Pll0LVal = 0x44440031, Pll0AlphaVal = 0x7aaa,
    Pll0ConfigVal = 0x25c400e7, Pll0ConfigUVal = 0x0a8060e0, Pll0ConfigU1Val = 0xf51dea20,
    Pll0UserCtlVal = 0x408 | PllOutputs, Pll0UserCtlUVal = 2, PllNeedsCal = 1u << 8,
    GdscOffMask = Sm8750GpuCxOnMask, GdscOffValue = 0,
    GccDdrssGpuAxi = 0, BranchOnUs = 200, KeptLMask = ~0u, RcgHwCtl = 1u << 20,
};
#else
enum {
    GdscOffMask = GdscPowerDownComplete, GdscOffValue = GdscPowerDownComplete,
    GccDdrssGpuAxi = 0x71150, BranchOnUs = 500, HubRcg = 0x93ec,
    KeptLMask = 0xffffff, RcgHwCtl = 0,
};
/* Linux gpucc-sm8750.c: gpu_cc_pll0_config (Taycan ELU), cal_l 0x44 in L[23:16]. */
enum {
    Pll0LVal = 0x00440034, Pll0AlphaVal = 0x1555, Pll0ConfigVal = 0x19660387, Pll0ConfigUVal = 0x098060a0,
    Pll0ConfigU1Val = 0xb416cb20, Pll0UserCtlVal = 0x00000400, Pll0UserCtlUVal = 0x00000002,
};

#endif

/* clk_branch_wait: what a branch toggle waits for. */
typedef enum {HaltSkip, HaltDelay, HaltWait} Halt;

typedef struct {
    const Sm8750GpuPowerIo *io;
    Sm8750GpuPowerTrace *trace;
} Ctx;

static Sm8750GpuPowerStatus rd(Ctx *c, unsigned block, uint32_t offset, uint32_t *value)
{
    c->trace->block = block;
    c->trace->offset = offset;
    c->trace->reads++;
    if (c->io->read32(c->io->cookie, block, offset, value)) {
        c->trace->value = ~0u;
        return Sm8750GpuPowerIoError;
    }
    c->trace->value = *value;
#if defined(XNU_SOC_SM8845)
    /* Reject an inaccessible word before it can satisfy ENABLE/HW_CTL
     * or supply the preserved bits of a read-modify-write. */
    if (*value == UINT32_MAX)
        return Sm8750GpuPowerUnexpectedState;
#endif
    return Sm8750GpuPowerOk;
}

static Sm8750GpuPowerStatus wr(Ctx *c, unsigned block, uint32_t offset, uint32_t value)
{
    c->trace->block = block;
    c->trace->offset = offset;
    c->trace->value = value;
    c->trace->writes++;
    return c->io->write32(c->io->cookie, block, offset, value) ? Sm8750GpuPowerIoError : Sm8750GpuPowerOk;
}

static Sm8750GpuPowerStatus wait_us(Ctx *c, unsigned microseconds)
{
    return c->io->delay_us(c->io->cookie, microseconds) ? Sm8750GpuPowerIoError : Sm8750GpuPowerOk;
}

/* Read-modify-write without requiring the write to read back (regmap_update_bits). */
static Sm8750GpuPowerStatus update(Ctx *c, unsigned block, uint32_t offset, uint32_t mask, uint32_t value)
{
    uint32_t old;
    Sm8750GpuPowerStatus s = rd(c, block, offset, &old);
    if (s || (old & mask) == value)
        return s;
    return wr(c, block, offset, (old & ~mask) | value);
}

/* GCC_APCS_CLOCK_BRANCH_ENA_VOTE 0x52000 also holds PCIe0's branch votes (PaganiWifi): the two read-modify-writes must not interleave.
 * The weak lock word of SOC kits/Sm8750Platform/PeripheralIO.h, the protocol its 0x52008 users follow: 0 free, else the holder's tag,
 * tried every 10 us for at most 50 ms; a holder that never gives it back does not stop the power sequence, the update then goes ahead. */
__attribute__((weak)) volatile uint32_t sm8750_gcc_vote_owner;
enum {GccVoteOwner = 0x41383330, GccVoteSteps = 5000};

static Sm8750GpuPowerStatus gcc_gpll0_vote(Ctx *c, uint32_t value)
{
    int locked = 0;
    for (unsigned step = 0; step < GccVoteSteps && !locked; step++) {
        uint32_t expected = 0;
        locked = __atomic_compare_exchange_n(&sm8750_gcc_vote_owner, &expected, GccVoteOwner, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
        if (!locked) {
            const Sm8750GpuPowerStatus s = wait_us(c, 10);
            if (s)
                return s;
        }
    }
    const Sm8750GpuPowerStatus s = update(c, Sm8750GpuGcc, GccClockVote, Gpll0Votes, value);
    if (locked) {
        uint32_t expected = GccVoteOwner;
        __atomic_compare_exchange_n(&sm8750_gcc_vote_owner, &expected, 0u, 0, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
    return s;
}

/* Read and compare: on a mismatch the trace already holds this register and its value. */
static Sm8750GpuPowerStatus expect(Ctx *c, unsigned block, uint32_t offset, uint32_t mask, uint32_t want)
{
    uint32_t value;
    Sm8750GpuPowerStatus s = rd(c, block, offset, &value);
    return s ? s : (value & mask) == want ? Sm8750GpuPowerOk : Sm8750GpuPowerUnexpectedState;
}

static Sm8750GpuPowerStatus poll(Ctx *c, unsigned block, uint32_t offset, uint32_t mask, uint32_t want,
    unsigned budget_us)
{
    for (unsigned spent = 0;; spent++) {
        uint32_t value;
        Sm8750GpuPowerStatus s = rd(c, block, offset, &value);
        if (s)
            return s;
        if ((value & mask) == want)
            return Sm8750GpuPowerOk;
        if (spent == budget_us)
            return Sm8750GpuPowerTimeout;
        if ((s = wait_us(c, 1)))
            return s;
    }
}

/* Linux clk_branch2_check_halt: a branch is on when CLK_OFF clears or its NOC FSM reports ON,
 * and off when CLK_OFF is set. A branch under hardware clock gating (HW_CTL) is not waited for. */
static int branch_settled(uint32_t value, int on)
{
    if (value & CbcrHwCtl)
        return 1;
    return on ? !(value & CbcrClkOff) || (value & CbcrNocFsm) == CbcrNocFsmOn : !!(value & CbcrClkOff);
}

/* clk_branch2 enable/disable. HaltWait polls (200 us, 500 us for Erhai on); HaltDelay, and voted
 * branches when turned off, get 10 us; HaltSkip nothing. */
static Sm8750GpuPowerStatus branch(Ctx *c, unsigned block, uint32_t cbcr, int on, Halt halt)
{
    Sm8750GpuPowerStatus s = update(c, block, cbcr, CbcrEnable, on ? CbcrEnable : 0);
    if (s || halt == HaltSkip)
        return s;
    if (halt == HaltDelay)
        return wait_us(c, 10);
    for (unsigned spent = 0, budget = on ? BranchOnUs : 200;; spent++) {
        uint32_t value;
        if ((s = rd(c, block, cbcr, &value)))
            return s;
#if defined(XNU_SOC_SM8845)
        /* gcc-alor.c marks only GEMNOC as HWCG among these clocks. */
        if (block != Sm8750GpuGcc || cbcr != GccGpuGemnocGfx)
            value &= ~CbcrHwCtl;
#endif
        if (branch_settled(value, on))
            return Sm8750GpuPowerOk;
        if (spent == budget)
            return Sm8750GpuPowerTimeout;
        if ((s = wait_us(c, 1)))
            return s;
    }
}

/* Critical CBCRs: Linux qcom_branch_set_clk_en, set with no status check. */
static Sm8750GpuPowerStatus critical(Ctx *c, unsigned block, uint32_t cbcr)
{
    return update(c, block, cbcr, CbcrEnable, CbcrEnable);
}

static Sm8750GpuPowerStatus deassert(Ctx *c, uint32_t bcr)
{
    uint32_t value;
    Sm8750GpuPowerStatus s = rd(c, Sm8750GpuGpuCc, bcr, &value);
    if (s || !(value & 1))
        return s;
    if ((s = wr(c, Sm8750GpuGpuCc, bcr, value & ~1u)))
        return s;
    return wait_us(c, 1);
}

/* clk_rcg2_shared_ops: force the root on, switch, latch with UPDATE, release. */
static Sm8750GpuPowerStatus rcg(Ctx *c, uint32_t cmd, uint32_t cfg)
{
    cfg |= RcgHwCtl;
    Sm8750GpuPowerStatus s = update(c, Sm8750GpuGpuCc, cmd, RcgRootEn, RcgRootEn);
    if (!s)
        s = poll(c, Sm8750GpuGpuCc, cmd, RcgRootOff, 0, 500);
    if (!s)
        s = update(c, Sm8750GpuGpuCc, cmd + 4, RcgCfgMask, cfg);
    if (!s)
        s = update(c, Sm8750GpuGpuCc, cmd, RcgUpdate, RcgUpdate);
    if (!s)
        s = poll(c, Sm8750GpuGpuCc, cmd, RcgUpdate, 0, 500);
    if (!s)
        s = update(c, Sm8750GpuGpuCc, cmd, RcgRootEn, 0);
    return s;
}

/* Erhai clk_rcg2_shared_disable: under a forced root, latch the safe source (XO, CFG 0), release. CFG stays 0: Linux keeps the
 * rate's configuration in software (parked_cfg) and rcg() programs it again at the power-up. Written back into CFG
 * unlatched (DIRTY_CFG set, CFG on PLL0 and GPLL0), it is what the RCGs took after a CX collapse of the SoC, sources that
 * no longer ran, and the CX GDSC's next power-up stalled (Linux reads CMD 0x80000000/0 and CFG 0/0 here; ours read
 * 0x80000010/0x10 and 0x201/0x505). This must happen while the old source still runs, so before PLL0 or the GPLL0 votes
 * go. A timeout is a warning (Linux ignores the force-enable result and only warns on UPDATE). */
static Sm8750GpuPowerStatus park(Ctx *c, uint32_t cmd, uint32_t warning)
{
#if defined(XNU_SOC_SM8845)
    /* clk_rcg2_disable parks on bi_tcxo / 1. Keep the old parent powered on a failed switch. */
    Sm8750GpuPowerStatus s = rcg(c, cmd, 1);
    if (s == Sm8750GpuPowerTimeout)
        c->trace->warnings |= warning;
    return s;
#else
    Sm8750GpuPowerStatus s;
    if ((s = update(c, Sm8750GpuGpuCc, cmd, RcgRootEn, RcgRootEn)))
        return s;
    if ((s = poll(c, Sm8750GpuGpuCc, cmd, RcgRootOff, 0, 500)) == Sm8750GpuPowerTimeout)
        s = Sm8750GpuPowerOk;
    if (s || (s = wr(c, Sm8750GpuGpuCc, cmd + 4, 0)) || (s = update(c, Sm8750GpuGpuCc, cmd, RcgUpdate, RcgUpdate)))
        return s;
    if ((s = poll(c, Sm8750GpuGpuCc, cmd, RcgUpdate, 0, 500)) == Sm8750GpuPowerTimeout) {
        c->trace->warnings |= warning;
        s = Sm8750GpuPowerOk;
    }
    return s ? s : update(c, Sm8750GpuGpuCc, cmd, RcgRootEn, 0);
#endif
}

#if defined(XNU_SOC_SM8845)
/* DISABLE_TO_OFF: keep the output mask, assert reset after entering standby. */
static Sm8750GpuPowerStatus pll0_stop(Ctx *c)
{
    Sm8750GpuPowerStatus s;
    if ((s = update(c, Sm8750GpuGpuCc, Pll0Mode, PllOutctrl, 0)) ||
        (s = wr(c, Sm8750GpuGpuCc, Pll0Opmode, PllStandby)))
        return s;
    return update(c, Sm8750GpuGpuCc, Pll0Mode, PllResetN, 0);
}
#endif

static Sm8750GpuPowerStatus pll0_run(Ctx *c)
{
    Sm8750GpuPowerStatus s;
    if ((s = update(c, Sm8750GpuGpuCc, Pll0Mode, PllResetN, PllResetN)) ||
        (s = wr(c, Sm8750GpuGpuCc, Pll0Opmode, PllRun)) ||
        (s = poll(c, Sm8750GpuGpuCc, Pll0Mode, PllLockDet, PllLockDet, 1500)) ||
        (s = update(c, Sm8750GpuGpuCc, Pll0UserCtl, PllOutputs, PllOutputs)))
        return s;
    return update(c, Sm8750GpuGpuCc, Pll0Mode, PllOutctrl, PllOutctrl);
}

/* An enabled PLL may feed a bootloader-owned mux. Never reset it to change its rate. */
static Sm8750GpuPowerStatus pll0(Ctx *c)
{
    uint32_t mode, opmode;
    Sm8750GpuPowerStatus s;
    if ((s = rd(c, Sm8750GpuGpuCc, Pll0Mode, &mode)) || (s = rd(c, Sm8750GpuGpuCc, Pll0Opmode, &opmode)))
        return s;
    if ((mode & PllOutctrl) && (opmode & PllRun)) {
        /* Enabled (trion_pll_is_enabled). Linux takes any running PLL; accept only our rate,
         * locked, with all outputs on, since anything else means another owner. */
        if ((s = expect(c, Sm8750GpuGpuCc, Pll0L, 0xffff, Pll0LVal & 0xffff)) ||
            (s = expect(c, Sm8750GpuGpuCc, Pll0Alpha, 0xffff, Pll0AlphaVal)) ||
            (s = expect(c, Sm8750GpuGpuCc, Pll0UserCtl, 0x2003c07, 0x407)) ||
            (s = expect(c, Sm8750GpuGpuCc, Pll0Opmode, ~0u, PllRun)))
            return s;
        return expect(c, Sm8750GpuGpuCc, Pll0Mode, PllLockDet | PllResetN | PllOutctrl,
            PllLockDet | PllResetN | PllOutctrl);
    }
#if defined(XNU_SOC_SM8845)
    uint32_t l;
    if ((s = expect(c, Sm8750GpuGpuCc, Pll0UserCtl, 1u << 25, 0)) ||
        (s = rd(c, Sm8750GpuGpuCc, Pll0L, &l)))
        return s;
    /* clk_lucid_evo_pll_configure leaves an inherited rate alone. Check it before writing. */
    if (l & 0xffff) {
        if ((l & 0xffff) != (Pll0LVal & 0xffff))
            return Sm8750GpuPowerUnexpectedState;
        if ((s = expect(c, Sm8750GpuGpuCc, Pll0Alpha, 0xffff, Pll0AlphaVal)) ||
            (s = expect(c, Sm8750GpuGpuCc, Pll0UserCtl, 0x3c00, 0x400)))
            return s;
    }
    if ((s = pll0_stop(c)))
        return s;
    const int program = !(l & 0xffff);
#else
    if ((s = update(c, Sm8750GpuGpuCc, Pll0Mode, PllOutctrl, 0)) ||
        (opmode != PllStandby && (s = wr(c, Sm8750GpuGpuCc, Pll0Opmode, PllStandby))))
        return s;
    const int program = 1;
#endif
    if (program) {
        if ((s = wr(c, Sm8750GpuGpuCc, Pll0L, Pll0LVal)) || (s = wr(c, Sm8750GpuGpuCc, Pll0Alpha, Pll0AlphaVal)) ||
            (s = wr(c, Sm8750GpuGpuCc, Pll0ConfigCtl, Pll0ConfigVal)) ||
            (s = wr(c, Sm8750GpuGpuCc, Pll0ConfigCtlU, Pll0ConfigUVal)) ||
            (s = wr(c, Sm8750GpuGpuCc, Pll0ConfigCtlU1, Pll0ConfigU1Val)) ||
            (s = wr(c, Sm8750GpuGpuCc, Pll0UserCtl, Pll0UserCtlVal)) ||
            (s = wr(c, Sm8750GpuGpuCc, Pll0UserCtlU, Pll0UserCtlUVal)))
            return s;
    }
#if defined(XNU_SOC_SM8845)
    if ((s = update(c, Sm8750GpuGpuCc, Pll0UserCtl, PllOutputs, PllOutputs)) ||
        (s = rd(c, Sm8750GpuGpuCc, Pll0Mode, &mode)))
        return s;
    if (mode & PllNeedsCal) {
        /* The caller holds MX LOW_SVS. gpucc-canoe allows 1.6 GHz at LOW_SVS_D1.
         * A retained calibration multiplier must fit that vote before RUN. */
        if ((s = rd(c, Sm8750GpuGpuCc, Pll0L, &l)))
            return s;
        uint32_t cal = (l >> 16) & 0xff;
        if (!cal || cal * 19200 > 1600000)
            return Sm8750GpuPowerUnexpectedState;
        if ((s = pll0_run(c)) || (s = pll0_stop(c)))
            return s;
    }
#endif
    return pll0_run(c);
}

#if defined(XNU_SOC_SM8845)
/* gpucc-canoe.c: the five branches left enabled at probe. The SMMU's vote (0x7000)
 * belongs to msm-arm-smmu-alor.dtsi and is released only after the SMMU users. */
const uint32_t Sm8750GpuDiagAonOffsets[Sm8750GpuDiagAon] = {0x93a4, 0x9008, 0x93e8, 0x9004, 0x90cc};
static const uint32_t waited_cbcrs[] = {0x90d4, 0x90e4, 0x90e8, 0x7000};
#else
const uint32_t Sm8750GpuDiagAonOffsets[Sm8750GpuDiagAon] = {0x9004, 0x9008, 0x9064, 0x90cc, 0x93a4, 0x93a8};
/* cx_gmu, cxo, hub_cx_int: DT GMU clocks; hlos1_vote_gpu_smmu: kgsl_smmu; demet, hub_aon: not in
 * the DT, kept from the author's tested sequence. All but cxo (BRANCH_HALT) are HALT_VOTED. */
static const uint32_t waited_cbcrs[] = {0x9010, 0x90d4, 0x90e4, 0x93e8, 0x90e8, 0x7000};
#endif
/* clk_branch2_aon_ops in gpucc-sm8750.c (cx_gmu, hub_aon, hub_cx_int): enabled, never disabled. */
static int aon_cbcr(uint32_t cbcr)
{
    return cbcr == 0x90d4 || cbcr == 0x93e8 || cbcr == 0x90e8;
}
enum {CxoCbcr = 0x90e4, WaitedCbcrs = sizeof(waited_cbcrs) / sizeof(waited_cbcrs[0])};

static int valid(const Sm8750GpuPowerIo *io, Sm8750GpuPowerTrace *trace)
{
    if (!io || !trace || !io->read32 || !io->write32 || !io->delay_us)
        return 0;
    *trace = (Sm8750GpuPowerTrace){0};
    return 1;
}

Sm8750GpuPowerStatus Sm8750GpuPowerOn(const Sm8750GpuPowerIo *io, Sm8750GpuPowerTrace *trace)
{
    uint32_t value;
    Sm8750GpuPowerStatus s;
    if (!valid(io, trace))
        return Sm8750GpuPowerArgument;
    Ctx ctx = {io, trace}, *c = &ctx;

    /* gcc_gpu_cfg_ahb_clk: set only if the boot chain left it off; then read it back on GCC and
     * give the branch 10 us, as the tested sequence did, before the first GPU_CC access. */
    trace->step = Sm8750GpuStepGccAhb;
    if ((s = rd(c, Sm8750GpuGcc, GccGpuCfgAhb, &value)))
        return s;
    if (!(value & CbcrEnable) && ((s = wr(c, Sm8750GpuGcc, GccGpuCfgAhb, value | CbcrEnable)) ||
        (s = rd(c, Sm8750GpuGcc, GccGpuCfgAhb, &value)) || (s = wait_us(c, 10))))
        return s;

    trace->step = Sm8750GpuStepResets;
    if ((s = deassert(c, CxBcr)) || (s = deassert(c, GmuBcr)))
        return s;

    /* Erhai gpu_cc_cx_gdsc: wait values 2/2/8, SW_COLLAPSE off, POWER_UP_COMPLETE in CFG_GDSCR, RETAIN_FF_ENABLE. The stock
     * device tree gives this GDSC qcom,support-cfg-gdscr, and the stock gdsc-regulator.c poll_gdsc_status then waits for
     * CFG_GDSCR bit 16, the GDSC's own power-up acknowledgement (gds_hw_ctrl is read only for its timeout message). The
     * GDS_HW_CTRL PWR_ON that Linux's gdsc.c polls instead stayed clear after a CX collapse of the SoC (0x2e000002). */
    trace->step = Sm8750GpuStepCxGdsc;
    if ((s = update(c, Sm8750GpuGpuCc, CxGdscr, 0xfff007, 0x228000)) || (s = wait_us(c, 1)) ||
        (s = poll(c, Sm8750GpuGpuCc, Sm8750GpuCxStatus, Sm8750GpuCxOnMask, Sm8750GpuCxOnMask, 2000)) || (s = wait_us(c, 1)) ||
        (s = update(c, Sm8750GpuGpuCc, CxGdscr, GdscRetainFf, GdscRetainFf)))
        return s;

    /* The critical clocks, which Linux sets once at probe. Not before the GDSC: in Linux GX_AHB_FF and CB read
     * disabled while it is off and enabled once it is on, unwritten (RETAIN_FF), and Linux writes nothing in GPU_CC before
     * its power-up. */
    for (size_t i = 0; i < Sm8750GpuDiagAon; i++)
        if ((s = critical(c, Sm8750GpuGpuCc, Sm8750GpuDiagAonOffsets[i])))
            return s;

    /* GPLL0 (600 MHz, owned by boot firmware) feeds the hub RCG: route it and check its rate. */
    trace->step = Sm8750GpuStepGpll0;
    if ((s = gcc_gpll0_vote(c, Gpll0Votes)) || (s = wait_us(c, 10)) ||
        (s = expect(c, Sm8750GpuGcc, GccGpll0Mode, PllLockDet, PllLockDet)) ||
        (s = expect(c, Sm8750GpuGcc, GccGpll0L, 0xffff, 0x1f)) ||
        (s = expect(c, Sm8750GpuGcc, GccGpll0Alpha, 0xffff, 0x4000)))
        return s;

    trace->step = Sm8750GpuStepPll0;
    if ((s = pll0(c)))
        return s;

    /* gmu_clk_src = PLL0_OUT_EVEN / 1 (Alor 475 MHz, Erhai 500 MHz); hub_clk_src = GPLL0 / 3 (200 MHz). */
    trace->step = Sm8750GpuStepRcg;
    if ((s = rcg(c, GmuRcg, 0x201)) || (s = rcg(c, HubRcg, 0x505)))
        return s;

    trace->step = Sm8750GpuStepBranches;
    if ((s = branch(c, Sm8750GpuGpuCc, AhbCbcr, 1, HaltDelay)))
        return s;
    for (size_t i = 0; i < WaitedCbcrs; i++)
        if ((s = branch(c, Sm8750GpuGpuCc, waited_cbcrs[i], 1, HaltWait)))
            return s;
    if (GccDdrssGpuAxi != 0 && (s = branch(c, Sm8750GpuGcc, GccDdrssGpuAxi, 1, HaltSkip)))
        return s;
    if ((s = branch(c, Sm8750GpuGcc, GccGpuGemnocGfx, 1, HaltWait)))
        return s;

    trace->step = Sm8750GpuStepDone;
    return Sm8750GpuPowerOk;
}

/* Masks: L carries CAL_L in [23:16] and the rate in [15:0]; ALPHA is 16 bits wide; GDSCR
 * keeps EN_REST/EN_FEW/CLK_DIS in [23:12] and RETAIN_FF in bit 11 (its low bits are the collapse request). */
const uint32_t Sm8750GpuKeptOffsets[Sm8750GpuKeptWords] = {
    Pll0L, Pll0Alpha, Pll0ConfigCtl, Pll0ConfigCtlU, Pll0ConfigCtlU1, Pll0UserCtlU, CxGdscr,
};
static const uint32_t kept_masks[Sm8750GpuKeptWords] = {
    KeptLMask, 0xffff, ~0u, ~0u, ~0u, ~0u, 0xfff000 | GdscRetainFf,
};

Sm8750GpuPowerStatus Sm8750GpuPowerReadKept(const Sm8750GpuPowerIo *io, uint32_t words[Sm8750GpuKeptWords])
{
    if (!io || !io->read32 || !words)
        return Sm8750GpuPowerArgument;
    for (unsigned i = 0; i < Sm8750GpuKeptWords; i++) {
        uint32_t value;
        if (io->read32(io->cookie, Sm8750GpuGpuCc, Sm8750GpuKeptOffsets[i], &value))
            return Sm8750GpuPowerIoError;
        words[i] = value & kept_masks[i];
    }
    return Sm8750GpuPowerOk;
}

const uint32_t Sm8750GpuGdscOffsets[Sm8750GpuGdscWords] = {CxGdscr, Sm8750GpuCxCfgGdscr, Sm8750GpuCxGdsHwCtrl};

Sm8750GpuPowerStatus Sm8750GpuPowerReadGdsc(const Sm8750GpuPowerIo *io, uint32_t words[Sm8750GpuGdscWords])
{
    if (!io || !io->read32 || !words)
        return Sm8750GpuPowerArgument;
    for (unsigned i = 0; i < Sm8750GpuGdscWords; i++)
        if (io->read32(io->cookie, Sm8750GpuGpuCc, Sm8750GpuGdscOffsets[i], &words[i]))
            return Sm8750GpuPowerIoError;
    return Sm8750GpuPowerOk;
}

const uint32_t Sm8750GpuDiagCfgOffsets[Sm8750GpuDiagCfg] = {0x9088, 0x908c, 0x9090};

Sm8750GpuPowerStatus Sm8750GpuPowerReadDiag(const Sm8750GpuPowerIo *io, Sm8750GpuPowerDiag *diag)
{
    if (!io || !io->read32 || !diag)
        return Sm8750GpuPowerArgument;
    for (unsigned i = 0; i < Sm8750GpuDiagCfg; i++)
        if (io->read32(io->cookie, Sm8750GpuGpuCc, Sm8750GpuDiagCfgOffsets[i], &diag->cfg[i]))
            return Sm8750GpuPowerIoError;
    for (unsigned i = 0; i < Sm8750GpuDiagAon; i++)
        if (io->read32(io->cookie, Sm8750GpuGpuCc, Sm8750GpuDiagAonOffsets[i], &diag->aon[i]))
            return Sm8750GpuPowerIoError;
    return io->read32(io->cookie, Sm8750GpuGcc, GccGpuCfgAhb, &diag->gcc_ahb) ||
           io->read32(io->cookie, Sm8750GpuGcc, GccClockVote, &diag->gcc_vote) ||
           io->read32(io->cookie, Sm8750GpuGcc, GccGpll0Mode, &diag->gpll0_mode) ? Sm8750GpuPowerIoError : Sm8750GpuPowerOk;
}

Sm8750GpuPowerStatus Sm8750GpuPowerOff(const Sm8750GpuPowerIo *io, Sm8750GpuPowerTrace *trace)
{
    uint32_t value;
    Sm8750GpuPowerStatus s;
    if (!valid(io, trace))
        return Sm8750GpuPowerArgument;
    Ctx ctx = {io, trace}, *c = &ctx;

    /* D1: branches off in reverse order; critical CBCRs, the always-on branches and gcc_gpu_cfg_ahb stay on. */
    trace->step = Sm8750GpuStepOffBranches;
    if ((s = branch(c, Sm8750GpuGcc, GccGpuGemnocGfx, 0, HaltDelay)))
        return s;
    if (GccDdrssGpuAxi != 0 && (s = branch(c, Sm8750GpuGcc, GccDdrssGpuAxi, 0, HaltSkip)))
        return s;
    for (size_t i = WaitedCbcrs; i-- > 0;) {
        if (aon_cbcr(waited_cbcrs[i]))
            continue;
        s = branch(c, Sm8750GpuGpuCc, waited_cbcrs[i], 0, waited_cbcrs[i] == CxoCbcr ? HaltWait : HaltDelay);
        if (s == Sm8750GpuPowerTimeout) {
            trace->warnings |= Sm8750GpuOffCxoStillOn;
            s = Sm8750GpuPowerOk;
        }
        if (s)
            return s;
    }
    if ((s = branch(c, Sm8750GpuGpuCc, AhbCbcr, 0, HaltDelay)))
        return s;

    trace->step = Sm8750GpuStepOffRcg;
    if ((s = park(c, HubRcg, Sm8750GpuOffHubRcgNotParked)) || (s = park(c, GmuRcg, Sm8750GpuOffGmuRcgNotParked)))
        return s;

#if defined(XNU_SOC_SM8845)
    trace->step = Sm8750GpuStepOffPll0;
    if ((s = pll0_stop(c)))
        return s;
#else
    /* D2: _alpha_pll_lucid_evo_disable without reset: RESET_N and the configuration stay. */
    trace->step = Sm8750GpuStepOffPll0;
    if ((s = update(c, Sm8750GpuGpuCc, Pll0Mode, PllOutctrl, 0)) ||
        (s = update(c, Sm8750GpuGpuCc, Pll0UserCtl, PllOutputs, 0)) ||
        (s = wr(c, Sm8750GpuGpuCc, Pll0Opmode, PllStandby)))
        return s;

#endif
    trace->step = Sm8750GpuStepOffGpll0;
    if ((s = gcc_gpll0_vote(c, 0)) || (s = wait_us(c, 10)))
        return s;

    /* VOTABLE: the GMU may still need CX. Sample the vote result once after 500 us. */
    trace->step = Sm8750GpuStepOffGdsc;
    if ((s = update(c, Sm8750GpuGpuCc, CxGdscr, GdscSwCollapse, GdscSwCollapse)) || (s = wait_us(c, 500)))
        return s;
    /* After a successful vote, unreadable status is still a warning.
     * Transport errors remain fatal, as for the vote itself. */
    s = rd(c, Sm8750GpuGpuCc, Sm8750GpuCxStatus, &value);
    if (s && s != Sm8750GpuPowerUnexpectedState)
        return s;
    if (value == UINT32_MAX || (value & GdscOffMask) != GdscOffValue)
        trace->warnings |= Sm8750GpuOffCxStillOn;

    trace->step = Sm8750GpuStepOffDone;
    return Sm8750GpuPowerOk;
}
