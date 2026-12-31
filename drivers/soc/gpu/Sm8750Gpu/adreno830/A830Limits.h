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
#define A830_SQE_FW_FILE_BYTES 122452u /* gen80900 */
#define A830_AQE_FW_FILE_BYTES 25428u
#else
#define A830_GPU_CLOCKS 16u
#define A830_GMU_CLOCKS 2u
#define A830_ACD_CAPACITY 16u
#define A830_DDR_BOOT 11u
#define A830_HAS_GBX 1
#define A830_SQE_FW_FILE_BYTES 111892u /* gen80000 */
#define A830_AQE_FW_FILE_BYTES 25340u
#endif

/* KGSL adreno_get_firmware skips the first dword. Both host allocations
 * and GPU mappings must fit the remaining image in complete 4 KiB pages. */
#define A830_FW_HEADER_BYTES 4u
#define A830_SQE_IMAGE_BYTES (A830_SQE_FW_FILE_BYTES - A830_FW_HEADER_BYTES)
#define A830_AQE_IMAGE_BYTES (A830_AQE_FW_FILE_BYTES - A830_FW_HEADER_BYTES)
#define A830_GPU_VA_SQE_BYTES ((A830_SQE_IMAGE_BYTES + 4095u) & ~4095u)
#define A830_GPU_VA_AQE_BYTES ((A830_AQE_IMAGE_BYTES + 4095u) & ~4095u)
#endif
