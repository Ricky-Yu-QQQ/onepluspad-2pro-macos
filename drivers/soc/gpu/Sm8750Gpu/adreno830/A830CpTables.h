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
static constexpr uint32_t fallbackGmem = 0;  // require the BR entry before use
#else
static constexpr auto &nonctxt = A830HwInitNonctxt;
static constexpr uint32_t fallbackGmem = A830_HWINIT_GMEM_PROTECT_VALUE;
#endif
}
#endif
