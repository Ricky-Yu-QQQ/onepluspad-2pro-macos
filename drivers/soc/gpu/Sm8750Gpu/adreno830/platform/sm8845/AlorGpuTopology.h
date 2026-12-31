/* SPDX-License-Identifier: MIT */
#ifndef ALOR_GPU_TOPOLOGY_H
#define ALOR_GPU_TOPOLOGY_H
#include <stdint.h>

/* kgsl gen8_get_gpu_slice_info / gen8_get_gmem_size. Keep this identity
 * separate from the GMU's protocol revision and the raw SMEM value. */
struct AlorGpuTopology {
    uint32_t chipId;
    uint32_t gmemBytes;
    uint32_t firstSlice;
};

constexpr AlorGpuTopology alorTopology(uint32_t raw, uint32_t enabled)
{
    const unsigned slices = __builtin_popcount(enabled & 7u);
    const unsigned field = slices << 4;
    if (!raw || !slices || slices > 2 || ((raw & 0xf0u) && (raw & 0xf0u) != field))
        return {};
    return {raw | field, slices * 1216u * 1024u, static_cast<uint32_t>(__builtin_ctz(enabled & 7u))};
}
// Only this exact two-slice KGSL part has a matching entry in pinned Mesa.
constexpr bool alorMesaProfile(AlorGpuTopology hw)
{
    return hw.chipId == 0x44030a20 && hw.gmemBytes == 2432u * 1024u;
}
#endif
