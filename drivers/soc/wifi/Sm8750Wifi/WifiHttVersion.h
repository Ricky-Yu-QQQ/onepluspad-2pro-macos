// SPDX-License-Identifier: BSD-2-Clause-Patent
// HTT base header shared by the WCN7860 and WCN7750 paths. The host's options are device-specific.
#pragma once
#include <stdint.h>

namespace sm8750wifi {

constexpr uint32_t kHttMsgVersionReq = 0x00, kHttT2hVersionConf = 0x00;
constexpr uint32_t kHttVersionMajor = 3;

// HTT_VER_CONF_MAJOR_M and HTT_VER_CONF_MINOR_M, after checking the type.
constexpr uint32_t httVersionMajor(uint32_t word) { return (word >> 16) & 0xffu; }
constexpr uint32_t httVersionMinor(uint32_t word) { return (word >> 8) & 0xffu; }

}  // namespace sm8750wifi
