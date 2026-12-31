/* SPDX-License-Identifier: MIT */
/* host-test: A830Votes.cpp Adreno830Status.cpp platform/sm8750/Sm8750Rpmh.c platform/sm8750/Sm8750SocInfo.c */
#include "A830Votes.h"
#include "Sm8750RpmhVote.h"
#include "Adreno830Status.h"
#include "platform/sm8845/AlorGpuLevels.h"
#include "tests/CmdDbImage.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" int sm8750_rpmh_write_batch(uint32_t, const sm8750_rpmh_cmd *, unsigned) { std::abort(); }

static uint8_t db[Sm8750CmdDbBytes];

static void database(bool gbx, uint32_t cnUnit = 10000, uint16_t cnWidth = 8, uint16_t highest = 448)
{
    const uint16_t gfx[16] = {0, 52, 56, 64, 80, 128, 144, 192, 224, 256, 320, 384, 416, 432, highest};
    const uint16_t mx[16] = {0, 56, 64, 128, 192, 256, 320, 384};
    const CmdDbImageEntry arcs[] = {
        {"cx.lvl", 0x30000, mx, 32}, {"mx.lvl", 0x30010, mx, 32},
        {"gfx.lvl", 0x30020, gfx, 32}, {"gmxc.lvl", 0x30030, mx, 32}, {"gbx.lvl", 0x30040, mx, 32},
    };
    const CmdDbImageBcm acv = {1, 1, 1, 0}, cn = {cnUnit, cnWidth, 2, 0};
    const CmdDbImageBcm sh = {4000000, 32, 0, 0}, mc = {4000000, 4, 1, 0};
    const CmdDbImageEntry bcms[] = {
        {"ACV", 0x50000, &acv, 8}, {"MC0", 0x50004, &mc, 8},
        {"CN0", 0x5000c, &cn, 8}, {"SH0", 0x50008, &sh, 8},
    };
    std::memset(db, 0, sizeof db);
    cmd_db_image_slave(db, Sm8750CmdDbSlaveBcm, bcms, 4);
    cmd_db_image_slave(db, Sm8750CmdDbSlaveArc, arcs, gbx ? 5 : 4);
}

static void tables(const Adreno830Board &board, bool gbx)
{
    database(gbx);
    A830VoteTables votes{};
    assert(A830Votes::build(db, board, &votes) == kIOReturnSuccess);
    assert(votes.levels == 17 && votes.initial == 1 && votes.gx_count == 18 && votes.cx_count == 6);
    assert(votes.perf_dwords == 73 && A830_HFI_HDR_DWORDS(votes.perf[0]) == 73);
    assert(votes.perf[3] == 18 && votes.perf[4] == 3 && votes.perf[59] == 6 && votes.perf[60] == 2);
    assert(votes.perf[7] == 0 && votes.gx[0].dep == 0xffffffffu && votes.perf[58] == 1225000);
    assert(votes.gx[1].khz == 195000 && votes.gx[1].dep == 0xffffc1ffu);
    assert(votes.gx[17].dep == 0xffffc7ffu && votes.gx[17].khz == 1225000);
    assert(votes.cx[0].khz == 0 && votes.cx[1].khz == 475000 && votes.perf[72] == 750000);
    assert(votes.cx[5].vote == (256u << 16 | 5u << 8 | 5u));
    assert(votes.acd_mask == 0x3fffe && votes.acd_levels == 17 && A830_HFI_HDR_DWORDS(votes.acd[0]) == 69);
    for (unsigned i = 0; i < 17; i++) {
        assert(votes.acd[5+i] == board.levels[0][i].acd);
        assert(votes.perf[10+3*i] == board.levels[0][i].khz);
    }
    for (unsigned i = 22; i < 69; ++i) assert(!votes.acd[i]);
    assert(votes.ddr_levels == 11 && votes.ddr_kbps[6] == 10687500 && votes.ddr_kbps[10] == 18671875);
    assert(votes.bw[A830BwDdrData+5*8+2] == 0x60000000 && votes.bw[A830BwDdrData+6*8+2] == 0x60000004);
    Sm8750RpmhResources res{};
    assert(Sm8750RpmhResourcesParse(db, &res) == Sm8750RpmhOk);
    for (auto rate : votes.ddr_kbps) {
        Sm8750RpmhRequest host{};
        assert(Sm8750RpmhHostDdrRequest(&res, 0, rate, &host) == Sm8750RpmhOk);
        assert(host.count == 3 && host.cmd[2].data == 0x40000000);
        assert((host.cmd[0].data & (1 << 29)) && (host.cmd[1].data & (1 << 29)));
        assert(Sm8750RpmhHostDdrRequest(&res, rate, 0, &host) == Sm8750RpmhOk);
        assert(host.cmd[2].data == 0x40000000);
    }
    assert(votes.bw[A830BwCnocData] == 0x40000000);
    assert(votes.bw[A830BwCnocData+6] == (0x60000000 | 20 << 14 | 20));
}

int main()
{
    Adreno830Board board{};
    AlorGpuLevels(&board);
    Adreno830ParseKnobs(&board, [](void *, const char *, uint32_t *) { return false; }, nullptr);
    assert(board.knobs.ddr_boot == 1 && board.knobs.ddr_floor == 0);
    Adreno830ParseKnobs(&board, [](void *, const char *name, uint32_t *val) {
        *val = 5;
        return !std::strcmp(name, "pagani-gpu-ddr");
    }, nullptr);
    assert(board.knobs.ddr_boot == 5 && board.knobs.ddr_floor == 0);
    tables(board, true);
    tables(board, false);

    A830VoteTables votes{};
    board.knobs.hfi = 1;
    assert(A830Votes::build(db, board, &votes) == kIOReturnUnsupported);
    board.knobs.hfi = 0;
    for (int i = 0; i < 2; ++i) {
        database(false, i ? 0 : 1000, i ? 4 : 0);
        assert(A830Votes::build(db, board, &votes) != kIOReturnSuccess);
    }
    database(true, 10000, 8, 436);
    assert(A830Votes::build(db, board, &votes) != kIOReturnSuccess && votes.error_step == A830VotesStepGx);
    database(true);
    board.gmu_khz[4] = board.gmu_khz[3];
    assert(A830Votes::build(db, board, &votes) != kIOReturnSuccess && votes.error_step == A830VotesStepCx);
    board.gmu_khz[4] = 750000;
    board.level_count[0] = 18;
    assert(A830Votes::build(db, board, &votes) != kIOReturnSuccess && votes.error_step == A830VotesStepLevels);

    uint16_t residency[17] = {};
    residency[16] = 987;
    adreno830_status.stage = A830SRunning;
    adreno830_status_dcvs(1225, 900, 17, 10, 195, 1225, 1, 99, residency);
    assert(((adreno830_status.aux[0] >> 40) & 255) == 17 && (adreno830_status.aux[3] >> 40) == 987);
    std::puts("PASS Gen8.9 clocks, bandwidth, ACD and residency");
}
