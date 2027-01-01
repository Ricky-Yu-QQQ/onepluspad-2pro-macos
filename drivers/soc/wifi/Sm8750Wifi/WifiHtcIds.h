// SPDX-License-Identifier: BSD-2-Clause-Patent
// Common transport fields and the normal service routes. OPPO ffca9066 htc.h:79–389,
// htc_services.h:34–76,124–139, ce_main.c:1278–1299. Integrated direct link and CE7 use other routes.
#pragma once
#include <stdint.h>

namespace sm8750wifi {

// pipe direction: 1 into the host, 2 out of the host, 3 both ways, 4 host to host.
enum CePipeDir : uint32_t { kCeDirNone = 0, kCeDirIn = 1, kCeDirOut = 2, kCeDirInOut = 3, kCeDirHostToHost = 4 };

constexpr uint32_t kCeFlagsDefault = 0, kCeFlagNoInterrupt = 8;
struct CePipeConfig { uint32_t pipe, dir, entries, bytesMax, flags; };

// The host transport's services and the pipes they use. A service identifier is group << 8 | index: group 0 reserved (control),
// 1 the firmware's message interface, 3 the host's data messages.
struct CeServiceConfig { uint32_t service, dir, pipe; };
constexpr uint32_t kSvcCtrl = 0x0001, kSvcWmiControl = 0x0100, kSvcWmiDataBe = 0x0101, kSvcWmiDataBk = 0x0102,
                   kSvcWmiDataVi = 0x0103, kSvcWmiDataVo = 0x0104, kSvcHttData = 0x0300;
constexpr CeServiceConfig kCeServices[] = {
  {kSvcWmiDataVo, kCeDirOut, 3}, {kSvcWmiDataVo, kCeDirIn, 2},
  {kSvcWmiDataBk, kCeDirOut, 3}, {kSvcWmiDataBk, kCeDirIn, 2},
  {kSvcWmiDataBe, kCeDirOut, 3}, {kSvcWmiDataBe, kCeDirIn, 2},
  {kSvcWmiDataVi, kCeDirOut, 3}, {kSvcWmiDataVi, kCeDirIn, 2},
  {kSvcWmiControl, kCeDirOut, 3}, {kSvcWmiControl, kCeDirIn, 2},
  {kSvcCtrl, kCeDirOut, 0}, {kSvcCtrl, kCeDirIn, 2},
  {kSvcHttData, kCeDirOut, 4}, {kSvcHttData, kCeDirIn, 1},
};
constexpr unsigned kCeServiceCount = sizeof kCeServices / sizeof kCeServices[0];

// ---- the host transport (HTC) ----
// Every message carries an 8-byte header: word0 endpoint (7:0) | flags (15:8) | payload length (31:16); word1 trailer length
// (7:0) | sequence (15:8). The control endpoint is 0; the firmware answers on the pipe the service's entry names.
constexpr uint32_t kHtcHeaderBytes = 8;
constexpr uint32_t kHtcHdrEndpointMask = 0xffu, kHtcHdrFlagsShift = 8, kHtcHdrLengthShift = 16;
constexpr uint32_t kHtcFlagNeedCreditUpdate = 0x01, kHtcFlagTrailerPresent = 0x02;
constexpr uint32_t kHtcCtrlTrailerShift = 0, kHtcCtrlSequenceShift = 8;
enum HtcMessage : uint16_t {
  kHtcMsgReady = 1, kHtcMsgConnectService = 2, kHtcMsgConnectServiceResp = 3, kHtcMsgSetupComplete = 4,
  kHtcMsgSetupCompleteEx = 5, kHtcMsgSuspendComplete = 6, kHtcMsgNackSuspend = 7, kHtcMsgWakeFromSuspend = 8,
};
// The ready message: word0 message id (15:0) | credit count (31:16); word1 credit size (15:0) | endpoints (23:16). The extended
// form adds word2: version (7:0) | messages per bundle (15:8).
// The connect request: word0 message id (15:0) | service (31:16); word1 connection flags (15:0) | metadata length (23:16).
// Its answer: word0 message id (15:0) | service (31:16); word1 status (7:0) | endpoint (15:8) | largest message (31:16).
constexpr uint32_t kHtcReadyCreditCountShift = 16, kHtcReadyCreditSizeMask = 0xffffu, kHtcReadyEndpointsShift = 16;
constexpr uint32_t kHtcMsgIdMask = 0xffffu, kHtcServiceShift = 16;
constexpr uint32_t kHtcConnFlagsMask = 0xffffu, kHtcConnRecvAllocShift = 8;
constexpr uint32_t kHtcConnFlagDisableCreditFlow = 1u << 3;
constexpr uint32_t kHtcRespStatusMask = 0xffu, kHtcRespEndpointShift = 8, kHtcRespMaxMessageShift = 16;
constexpr uint32_t kHtcConnStatusSuccess = 0;
// The trailer's records: an identifier, a length, two padding bytes, then the records themselves; a credit report is one
// endpoint and one credit count per four bytes.
constexpr uint32_t kHtcRecordCredits = 1, kHtcRecordHeaderBytes = 4, kHtcCreditReportBytes = 4;
// Local endpoint capacity. The firmware advertises its own bound in READY.
constexpr unsigned kHtcEndpoints = 9, kHtcMaxControlMessage = 256, kHtcMaxMessage = 4096;

}  // namespace sm8750wifi
