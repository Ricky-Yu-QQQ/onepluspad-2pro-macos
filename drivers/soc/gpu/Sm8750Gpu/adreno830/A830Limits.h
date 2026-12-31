/* SPDX-License-Identifier: MIT */
#ifndef A830_LIMITS_H
#define A830_LIMITS_H

/* Positive clock rates only. PERF carries an extra off row. ACD has a
 * fixed payload size, even when the board describes fewer OPPs. */
#if defined(XNU_SOC_SM8845)
#define A830_GPU_CLOCKS 17u
#define A830_GMU_CLOCKS 5u
#define A830_ACD_CAPACITY 32u
#define A830_DDR_BOOT 1u /* bus vote of the initial 195 MHz OPP */
#define A830_HAS_GBX 0
#else
#define A830_GPU_CLOCKS 16u
#define A830_GMU_CLOCKS 2u
#define A830_ACD_CAPACITY 16u
#define A830_DDR_BOOT 11u
#define A830_HAS_GBX 1
#endif
#endif
