/* SPDX-License-Identifier: MIT */
#ifndef A830_LIMITS_H
#define A830_LIMITS_H

/* Hardware limits and defaults for each Adreno variant.
 * KGSL gen8_start: UBWC mode and HBB must also match DeviceInfo.
 * KGSL adreno_gen8_gmu.c: GENERAL_10 is ADRENO_GMU_REV, distinct from the SMEM chip id.
 * Mesa 41040220 freedreno_devices.py and fd6_gmem_cache.h: VPC, color and depth
 * are allocated from the end of GMEM per CCU. */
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
#define A830_GMU_FW_FILE_BYTES          111686u                /* gen80900_gmu.bin */
#define A830_GMU_CORE_FW_VERSION        0x50030019u
#define A830_GMU_PWR_FW_VERSION         0x50000024u
#define A830_GMU_CHIPID                 0x08090000u

#define A830_GMEM_BYTES                 (2432u * 1024u)
#define A830_SHADER_PROCESSORS          4u  /* Mesa 41040220, A829 */
/* KGSL adreno-gpulist.h:4026 and adreno.c:159-172. SQE v0.2 supplies 1276 KiB plus
 * the full 2432 KiB GMEM. Keep this maximum even on ring 0 and reduced-slice parts. */
#define A830_PREEMPT_RECORD_BYTES       (3708u * 1024u)

#define A830_UBWC_VERSION               6u
#define A830_UBWC_MODE_TAG              5u
#define A830_UBWC_YUV_NOT_COMP_TO_FC    1u
#define A830_UBWC_AMSBC                 0u
#define A830_UBWC_RGB565_PREDICATOR     0u
#define A830_RB_CCU_NC_MODE_CNTL_VALUE  0x00000046u
#define A830_RB_CMP_NC_MODE_CNTL_VALUE  0x00028040u
#define A830_CCU_SYSMEM_COLOR_OFFSET (A830_GMEM_BYTES - A830_SHADER_PROCESSORS * (24u + 128u + 48u + 128u) * 1024u)
#define A830_CCU_SYSMEM_DEPTH_OFFSET (A830_CCU_SYSMEM_COLOR_OFFSET - A830_SHADER_PROCESSORS * 192u * 1024u)
#define A830_CCU_DEPTH_FRACTION 3u /* THREE_QUARTER */
#else
#define A830_GPU_CLOCKS 16u
#define A830_GMU_CLOCKS 2u
#define A830_ACD_CAPACITY 16u
#define A830_DDR_BOOT 11u
#define A830_HAS_GBX 1
#define A830_SQE_FW_FILE_BYTES 111892u /* gen80000 */
#define A830_AQE_FW_FILE_BYTES 25340u
#define A830_GMU_FW_FILE_BYTES          88896u                 /* gen80000_gmu.bin */
#define A830_GMU_CORE_FW_VERSION        0x50010019u            /* 5.1.25 */
#define A830_GMU_PWR_FW_VERSION         0x50000112u
#define A830_GMU_CHIPID                 0x08000100u     /* GENERAL_10：ADRENO_GMU_REV(8.0.1) [KGSL] = gmu_chipid [LNX] = [BIN] */

#define A830_GMEM_BYTES                 0x00C00000u    /* 12 MiB */
#define A830_SHADER_PROCESSORS          6u             /* Mesa freedreno_devices.py: num_ccu */
#define A830_PREEMPT_RECORD_BYTES       (13536u * 1024u)   /* [LNX a8xx_catalog.c A830 preempt_record_size][KGSL GEN8_CP_CTXRECORD_SIZE_IN_BYTES] */

#define A830_UBWC_VERSION               5u
#define A830_UBWC_MODE_TAG              4u
#define A830_UBWC_YUV_NOT_COMP_TO_FC    0u
#define A830_UBWC_AMSBC                 1u
#define A830_UBWC_RGB565_PREDICATOR     1u
#define A830_RB_CCU_NC_MODE_CNTL_VALUE  0x00000006u
#define A830_RB_CMP_NC_MODE_CNTL_VALUE  0x00020006u
#define A830_CCU_DEPTH_FRACTION 0u
#define A830_CCU_SYSMEM_DEPTH_OFFSET    0x00870000u
#define A830_CCU_SYSMEM_COLOR_OFFSET    0x009F0000u
#define A830_HFI_ACD_ENABLE_BY_LEVEL    0x00000FF0u     /* 11 档表：GMU 档 4..11 有 ACD 值 */
#endif

/* KGSL adreno_get_firmware skips the first dword. Both host allocations
 * and GPU mappings must fit the remaining image in complete 4 KiB pages. */
#define A830_FW_HEADER_BYTES 4u
#define A830_SQE_IMAGE_BYTES (A830_SQE_FW_FILE_BYTES - A830_FW_HEADER_BYTES)
#define A830_AQE_IMAGE_BYTES (A830_AQE_FW_FILE_BYTES - A830_FW_HEADER_BYTES)
#define A830_GPU_VA_SQE_BYTES ((A830_SQE_IMAGE_BYTES + 4095u) & ~4095u)
#define A830_GPU_VA_AQE_BYTES ((A830_AQE_IMAGE_BYTES + 4095u) & ~4095u)
#endif
