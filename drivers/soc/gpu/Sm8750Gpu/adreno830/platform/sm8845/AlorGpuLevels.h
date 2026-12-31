/* SPDX-License-Identifier: MIT */
#ifndef ALOR_GPU_LEVELS_H
#define ALOR_GPU_LEVELS_H
#include "Adreno830Board.h"

/* OPPO SM8845 graphics-devicetree ffca9066, alor-gpu{,-pwrlevels}.dtsi.
 * One wildcard SKU. Reverse DT order for the driver's ascending OPP table. */
static inline void AlorGpuLevels(Adreno830Board *board)
{
    static constexpr Adreno830Level levels[] = {
        /* kHz, ARC, bus min/target/max, reserved, ACD */
        { 195000,  52,  1,  1,  2, 0, 0xc82f5ffdu},
        { 301000,  56,  1,  2,  2, 0, 0xc82f5ffdu},
        { 403000,  64,  1,  2,  3, 0, 0xc8295ffdu},
        { 500000,  80,  1,  2,  3, 0, 0xc8295ffdu},
        { 589000, 128,  2,  3,  5, 0, 0xc02b5ffdu},
        { 646000, 144,  3,  3,  7, 0, 0x882f5ffdu},
        { 714000, 192,  3,  3,  7, 0, 0x882f5ffdu},
        { 732000, 224,  3,  5,  7, 0, 0x882e5ffdu},
        { 795000, 256,  5,  7,  8, 0, 0x882d5ffdu},
        { 826000, 288,  5,  7,  8, 0, 0x882c5ffdu},
        { 891000, 320,  5,  7,  8, 0, 0xa82b5ffdu},
        { 925000, 336,  5,  7,  8, 0, 0xa82b5ffdu},
        { 975000, 384,  5,  8,  9, 0, 0x882b5ffdu},
        {1025000, 400,  6,  8,  9, 0, 0xa82a5ffdu},
        {1075000, 416,  6,  8,  9, 0, 0x882a5ffdu},
        {1150000, 432, 10, 10, 10, 0, 0xa8295ffdu},
        {1225000, 448, 10, 10, 10, 0, 0x88295ffdu},
    };
    /* GMU bandwidth in the DT's units (MHz * 4000000 / 1024). */
    static constexpr uint32_t ddr[] = {
        0, 2136718, 5285156, 6074218, 6671875, 8171875,
        10687500, 12449218, 14398437, 16500000, 18671875,
    };
    constexpr uint32_t khz[] = {475000, 575000, 700000, 725000, 750000};
    constexpr uint32_t vlvl[] = {56, 64, 128, 192, 256};
    constexpr unsigned count = sizeof levels / sizeof *levels;
    static_assert(count == Adreno830LevelMax && count < 32 && count <= A830_ACD_CAPACITY);
    static_assert(sizeof khz == sizeof board->gmu_khz && sizeof vlvl == sizeof board->gmu_vlvl);
    static_assert(levels[0].bus == A830_DDR_BOOT);
    board->levels[0] = levels;
    board->common_level_count = board->level_count[0] = count;
    board->initial_level[0] = 16; // DT index before reversal
    board->bin_sku_count[0] = 1;
    board->bin_sku[0][0] = 0;
    board->ddr_kbps = ddr;
    board->ddr_levels = sizeof ddr / sizeof *ddr;
    board->cnoc_levels[0] = 0;
    board->cnoc_levels[1] = 100;
    for (unsigned i = 0; i < A830_GMU_CLOCKS; ++i) {
        board->gmu_khz[i] = khz[i];
        board->gmu_vlvl[i] = vlvl[i];
    }
}
#endif
