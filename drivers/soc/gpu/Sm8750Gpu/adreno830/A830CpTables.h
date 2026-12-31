/* SPDX-License-Identifier: MIT */
#ifndef A830_CP_TABLES_H
#define A830_CP_TABLES_H
#include "A830HwInit.h"
#if defined(XNU_SOC_SM8845)
#include "platform/sm8845/AlorHwInit.h"
#endif

namespace a830tables {
#if defined(XNU_SOC_SM8845)
static constexpr auto &nonctxt = alor::nonctxt;
static constexpr auto &protect = alor::protect;
static constexpr auto &ifpc = alor::ifpc;
static constexpr auto &pwrup = alor::pwrup;
static constexpr auto &dynamic = alor::dynamic;
static constexpr uint32_t triplets = 65;
static constexpr uint32_t fallbackGmem = 0;  // require the BR entry before use
#else
static constexpr auto &nonctxt = A830HwInitNonctxt;
static constexpr auto &protect = A830HwInitProtectRegs;
static constexpr auto &ifpc = A830HwInitIfpc;
static constexpr auto &pwrup = A830HwInitPwrup;
static constexpr auto &dynamic = A830HwInitDynPwrup;
static constexpr uint32_t triplets = A830_HWINIT_DYN_TRIPLETS;
static constexpr uint32_t fallbackGmem = A830_HWINIT_GMEM_PROTECT_VALUE;
#endif
static constexpr uint32_t ifpcCount = sizeof(ifpc) / sizeof(*ifpc);
static constexpr uint32_t pwrupCount = sizeof(pwrup) / sizeof(*pwrup);
static_assert(16 + 8 * (ifpcCount + pwrupCount) + 12 * triplets <= 4096, "CP page overflow");
}
#endif
