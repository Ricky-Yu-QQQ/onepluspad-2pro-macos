// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

// Shared by the WCN and USB power sequences. No radio board configuration.
// rpmh-regulator.c:103-110,891 (OPPO bff9b447), indices scaled by four.
// A VRM resource: the set point in mV at +0, the enable at +4, the mode at +8 (7 = NPM). Same layout as Sm8750Wifi's VrmCmd.
typedef struct Sm8750WcnVrmCmd { uint32_t reg, value; } Sm8750WcnVrmCmd;
enum { Sm8750WcnVrmVoltage = 0, Sm8750WcnVrmEnable = 4, Sm8750WcnVrmMode = 8, Sm8750WcnVrmModeNpm = 7 };
