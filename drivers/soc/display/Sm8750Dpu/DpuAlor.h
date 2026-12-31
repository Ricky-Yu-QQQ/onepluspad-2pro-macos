// SPDX-License-Identifier: BSD-2-Clause-Patent
// SM8845 (Alor), SDE 13.1. Hardware facts from oppo-source Linux:
// ffca9066 alor-sde-common.dtsi (MDSS, pipes, DSI), alor.dtsi (DISP_CC)
// bff9b447 dispcc-canoe.c, gcc-alor.c, gdsc.c (clock status and power gate).
#pragma once
#include <stdint.h>

namespace sm8750dpu {
constexpr uint64_t kMdss = 0x09800000;
constexpr uint32_t kMdpBytes = 0x1c8800 - 0x1000;
constexpr uint64_t kVbif = 0x09b16000, kRegDma = 0x09b60000;
constexpr uint64_t kDsi[2] = {0x09ac0000, 0x09ac3000};
constexpr uint32_t kDsiBytes = 0x1000;
constexpr uint64_t kDsiPhy[2] = {0x09ac1000, 0x09ac4000};
constexpr uint64_t kDsiPll[2] = {0x09ac1500, 0x09ac4500};
constexpr uint64_t kDispCc = 0x09ba2000;
constexpr uint32_t kGccDispHfAxi = 0x2701c;
constexpr uint32_t kCcMdssGdsc = 0x9000, kCcAhb = 0x80c4, kCcMdp = 0x8010, kCcVsync = 0x8040, kCcPclk0 = 0x8004, kCcPclk1 = 0x8008,
                   kCcByte0 = 0x8044, kCcByte1 = 0x804c, kCcEsc0 = 0x8054, kCcMdpRcg = 0x8164;
// POLL_CFG_GDSCR. POWER_UP_COMPLETE is bit 16 in CFG_GDSCR. The control register remains at +0x9000.
constexpr uint32_t kCcPowerStatus = kCcMdssGdsc + 4, kCcPowered = 1u << 16;

// The DT gives offsets from MDSS. The driver adds them to MDP, at MDSS + 0x1000.
constexpr uint32_t fromMdss(uint32_t offset) { return offset - 0x1000; }
constexpr uint32_t kPipeBase[] = {
  fromMdss(0x2c000), fromMdss(0x35000), fromMdss(0x3e000), fromMdss(0x47000),
  fromMdss(0x98000), fromMdss(0xa1000), fromMdss(0xaa000), fromMdss(0xb3000), fromMdss(0xbc000), fromMdss(0xc5000)};
constexpr uint32_t kUcsc[2] = {0x1600, 0x3600};
constexpr uint32_t kCtlBase = fromMdss(0x20000), kCtlStride = 0x1000;
constexpr uint32_t kLmBase = fromMdss(0x104000), kLmStride = 0x8000;
constexpr uint32_t kDsppBase = fromMdss(0x106000), kDsppStride = 0x8000;
constexpr uint32_t kMerge3dBase[4] = {fromMdss(0x164000), fromMdss(0x165000), fromMdss(0x166000), fromMdss(0x167000)};
// Each pair of encoder offsets shares one physical core. The last two merge blocks are for writeback.
constexpr uint32_t kDscBase = fromMdss(0x182000), kDscStride = 0x2000;
constexpr unsigned kDscCount = 2;
constexpr uint32_t kIntfBase = fromMdss(0x18e000), kIntfStride = 0x1000;

// sde_hw_sspp.h:93–94, sde_hw_sspp_v1.c:23–115. Source plane n is local to each record.
constexpr bool kSeparateRecords = true;
constexpr uint32_t kVigScaler = 0x2000, kVigScalerVersion = 0x3005, kVigCsc = 0x1800;
// The two extension pairs are colour 0 and ODX. There is no third requested-size word.
constexpr uint32_t kPixelExt[] = {0x1024, 0x1040};
constexpr unsigned kUbwcVersion = 6;   // alor-sde-common.dtsi:165
constexpr uint32_t kMultirect = 0x10, kAddrConfig = 0x14, kQosCtrl = 0x28, kDangerLut = 0x2c,
                   kSafeLut = 0x30, kCreqLut0 = 0x34, kCreqLut1 = 0x38;
constexpr uint32_t kSrcFormat = 0x1000, kUnpack = 0x1004, kOpMode = 0x1008, kConstColor = 0x100c,
                   kSrcSize = 0x1014, kSrcXy = 0x1018, kOutSize = 0x101c, kOutXy = 0x1020,
                   kSrc0Addr = 0x104c, kSrc1Addr = 0x1050, kSrc2Addr = 0x1054, kSrc3Addr = 0x1058,
                   kYStride0 = 0x105c, kYStride1 = 0x1060, kAddrSwStatus = 0x1074, kCdpCntl = 0x1078,
                   kUbwcStatic = 0x1090, kUbwcError = 0x10d0;
constexpr uint32_t kSrcFormatRec1 = 0x3000, kUnpackRec1 = 0x3004, kOpModeRec1 = 0x3008,
                   kSrcSizeRec1 = 0x3014, kSrcXyRec1 = 0x3018, kOutSizeRec1 = 0x301c, kOutXyRec1 = 0x3020,
                   kSrc0AddrRec1 = 0x304c, kYStride0Rec1 = 0x305c;
}  // namespace sm8750dpu
