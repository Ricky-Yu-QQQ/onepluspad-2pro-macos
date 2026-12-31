// SPDX-License-Identifier: BSD-2-Clause-Patent
// Source and scaler registers, independent of the panel geometry.
#pragma once
#include <stdint.h>
#if defined(XNU_SOC_SM8845)
#include "DpuAlor.h"
#endif

namespace sm8750dpu {
// Registers (msm dpu_hw_sspp.c). Sizes and positions are height << 16 | width, y << 16 | x. Rect 1 (multirect) has its own copies.
#if !defined(XNU_SOC_SM8845)
constexpr bool kSeparateRecords = false;
constexpr uint32_t kVigScaler = 0xa00, kVigScalerVersion = 0x3004, kVigCsc = 0x1a00;
constexpr uint32_t kPixelExt[] = {0x100, 0x110, 0x120};
constexpr unsigned kUbwcVersion = 5;
constexpr uint32_t kSrcSize = 0x00, kSrcXy = 0x08, kOutSize = 0x0c, kOutXy = 0x10, kSrc0Addr = 0x14, kSrc1Addr = 0x18,
                   kSrc2Addr = 0x1c, kSrc3Addr = 0x20, kYStride0 = 0x24, kYStride1 = 0x28, kSrcFormat = 0x30, kUnpack = 0x34,
                   kOpMode = 0x38, kConstColor = 0x3c, kUbwcStatic = 0x44, kFetchConfig = 0x48, kDangerLut = 0x60,
                   kSafeLut = 0x64, kQosCtrl = 0x6c, kAddrSwStatus = 0x70, kCreqLut0 = 0x74, kCreqLut1 = 0x78,
                   kCdpCntl = 0x134, kUbwcError = 0x138, kOutSizeRec1 = 0x160, kOutXyRec1 = 0x164, kSrcXyRec1 = 0x168,
                   kSrcSizeRec1 = 0x16c, kMultirect = 0x170, kSrcFormatRec1 = 0x174, kUnpackRec1 = 0x178, kOpModeRec1 = 0x17c;
constexpr uint32_t kSrc0AddrRec1 = kSrc1Addr, kYStride0Rec1 = kYStride0;
#endif
// The separate layout enables rects 0 and 1 with bits 0 and 1. A solo pipe uses neither.
constexpr bool usesRect1(uint32_t ctrl) { return ctrl & (kSeparateRecords ? 2u : 1u); }
constexpr bool validRecords(uint32_t ctrl) { return !kSeparateRecords || !ctrl || (ctrl & 3u) == 3u; }
}  // namespace sm8750dpu
