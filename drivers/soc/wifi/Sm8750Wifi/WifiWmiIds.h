// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>

namespace sm8750wifi {

// ---- the firmware's own message interface (WMI) ----
// Commands and events have a 4-byte header (identifier in bits 23:0) followed by TLVs. A TLV's header is one
// 32-bit word: length (15:0) and tag (31:16), and its value is padded to a whole number of words.
constexpr uint32_t kWmiCmdHeaderBytes = 4, kWmiTlvHeaderBytes = 4;
constexpr uint32_t kWmiCmdIdMask = 0xffffffu;
constexpr uint32_t kWmiTlvLenMask = 0xffffu, kWmiTlvTagShift = 16;
enum WmiCommand : uint32_t {
  kWmiCmdInit = 0x00001, kWmiCmdStartScan = 0x03001, kWmiCmdStopScan = 0x03002, kWmiCmdScanChanList = 0x03003,
  kWmiCmdPdevSetParam = 0x04003, kWmiCmdPdevSetHwMode = 0x0401e, kWmiCmdVdevCreate = 0x05001, kWmiCmdVdevDelete = 0x05002,
};
enum WmiEvent : uint32_t {
  kWmiEvtServiceReady = 0x00001, kWmiEvtReady = 0x00002, kWmiEvtServiceAvailable = 0x00003, kWmiEvtScan = 0x03001,
  kWmiEvtChanInfo = 0x04002, kWmiEvtServiceReadyExt = 0x04009, kWmiEvtPdevSetHwModeResp = 0x04010,
  kWmiEvtServiceReadyExt2 = 0x04022, kWmiEvtVdevDeleteResp = 0x05006, kWmiEvtMgmtRx = 0x07001, kWmiEvtDebugMessage = 0x1d003,
  kWmiEvtDiag = 0x1d011, kWmiEvtRegChanListCc = 0x3a001, kWmiEvtRegChanListCcExt = 0x3a003,
};
enum WmiTag : uint32_t {
  kWmiTagArrayUint32 = 0x010, kWmiTagArrayByte = 0x011, kWmiTagArrayStruct = 0x012, kWmiTagArrayFixedStruct = 0x013,
  kWmiTagServiceReadyEvent = 0x020, kWmiTagHalRegCapabilities = 0x021, kWmiTagHostMemRequest = 0x022, kWmiTagReadyEvent = 0x023,
  kWmiTagScanEvent = 0x024, kWmiTagMgmtRxHeader = 0x02c, kWmiTagInitCmd = 0x04a, kWmiTagResourceConfig = 0x04b,
  kWmiTagHostMemoryChunk = 0x04c, kWmiTagStartScanCmd = 0x04d, kWmiTagStopScanCmd = 0x04e, kWmiTagChannel = 0x050,
  kWmiTagPdevSetParamCmd = 0x052, kWmiTagVdevCreateCmd = 0x056, kWmiTagVdevDeleteCmd = 0x057,
  kWmiTagVdevTxrxStreams = 0x19b, kWmiTagServiceReadyExtEvent = 0x1ac, kWmiTagVdevDeleteRespEvent = 0x1c2,
  kWmiTagPdevSetHwModeCmd = 0x203, kWmiTagPdevSetHwModeResp = 0x206, kWmiTagMacPhyCapabilities = 0x210,
  kWmiTagHwModeCapabilities = 0x211, kWmiTagSocMacPhyHwModeCaps = 0x212, kWmiTagHalRegCapabilitiesExt = 0x213,
  kWmiTagSocHalRegCapabilities = 0x214, kWmiTagServiceAvailableEvent = 0x22f,
  kWmiTagPdevBandToMac = 0x24b, kWmiTagHeRateSet = 0x285,
  kWmiTagServiceReadyExt2Event = 0x334, kWmiTagMacPhyCapabilitiesExt = 0x36f,
};
// WMI_TLV_SERVICE_11AX in wmi_service_ready_event bitmap (4 bits/word, ath12k/wmi.h:2142, wmi.c:679).
constexpr uint32_t kWmiSvc11ax = 98;
// WMI_TLV_SERVICE_HW_DB2DBM_CONVERSION_SUPPORT (ath12k/wmi.h): the firmware's SNR words are already dBm. Services from 128 on come
// in WMI_SERVICE_AVAILABLE, 32 bits per word after the segment offset (ath12k_wmi_tlv_services_parser).
constexpr uint32_t kWmiSvcDb2Dbm = 178, kWmiSvcExtFirst = 128;

}  // namespace sm8750wifi
