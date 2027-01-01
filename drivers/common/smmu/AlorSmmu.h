// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace sm8750smmu {
// OPPO Android bff9b447 arm-smmu.c:3078-3120,3221-3247 and arm-smmu-qcom.c:1937-1954.
// The Alor Apps SMMU uses qsmmuv500_cfg_probe. Inspect all reported groups
// for ownership. Only the first 128 may be written (Linux e8702034 arm-smmu-qcom.c:475-486).
constexpr unsigned alorStreamGroups(uint32_t id0, uint32_t scr0)
{
    constexpr uint32_t sms = 1u << 27, clientPd = 1u, exidEnable = 1u << 3;
    return (id0 & sms) && !(scr0 & (clientPd | exidEnable)) ? id0 & 255u : 0;
}
}  // namespace sm8750smmu
