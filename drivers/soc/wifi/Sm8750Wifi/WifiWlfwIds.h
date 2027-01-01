// SPDX-License-Identifier: BSD-2-Clause-Patent
// The two WLFW clients share the service and message format, not the instance or the bring-up sequence.
#pragma once
#include <stdint.h>

namespace sm8750wifi {

constexpr uint32_t kWlfwService = 0x45, kWlfwVersion = 1;
constexpr uint32_t kFirmwareModeNormal = 0, kFirmwareModeOff = 4;
enum WlfwMessage : uint16_t {
  kWlfwIndRegister = 0x0020, kWlfwReadyInd = 0x0021, kWlfwWlanMode = 0x0022, kWlfwWlanCfg = 0x0023, kWlfwCap = 0x0024,
  kWlfwBdfDownload = 0x0025, kWlfwWlanIni = 0x002f, kWlfwHostCap = 0x0034, kWlfwRequestMemInd = 0x0035,
  kWlfwRespondMem = 0x0036, kWlfwFwMemReadyInd = 0x0037, kWlfwInitDoneInd = 0x0038, kWlfwM3Info = 0x003c,
  kWlfwCalDoneInd = 0x003e, kWlfwQdssDownload = 0x0044, kWlfwDeviceInfo = 0x004c, kWlfwPhyCap = 0x0057, kWlfwAuxUcInfo = 0x005a,
};
// The client identifier the host announces when it registers for indications, and the largest data payload one download message
// carries (both facts of the service).
constexpr uint32_t kWlfwClientId = 0x4b4e454c, kWlfwMaxDataBytes = 6144;
constexpr uint64_t kWlfwFeatureAuxUc = 1ull << 6;
enum WlfwBdfType : uint8_t { kBdfTypeBin = 0, kBdfTypeElf = 1, kBdfTypeRegdb = 4, kBdfTypeCalibration = 5 };

}  // namespace sm8750wifi
