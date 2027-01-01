// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPD2515 WCN7750. Encode the ICNSS2 non-debug boot exchange for offline replay. No transport or radio operations.
#pragma once
#include "WifiWlfwFields.h"

namespace ivy::wlan {

// OPPO ICNSS2 qmi.c:42,3576–3581. The QRTR service instance is independent of the remote SMEM processor ID.
constexpr uint32_t instance = (3u << 8) | sm8750wifi::kWlfwVersion;

// alor-wcn7750.dtsi:77–104,243–246, alor-reserved-memory.dtsi:254–258. Fastmap covers both windows,
// but ordinary DMA ends at the start of IPA. The fixed MSA is separate and ends at global_sync_mem.
constexpr uint64_t iova = 0xb0000000, ipa = 0xc0000000, ipaSize = 0x10000;
constexpr uint64_t msa = 0xd6e00000, msaSize = 0xc00000;

inline void indications(sm8750wifi::QmiWriter &w) {
    // ICNSS2 qmi.c:600–648, wlan_firmware_service_v01.c:1292–1781. No MSA_READY or PCIe memory requests.
    sm8750wifi::qmiU8(w, 0x10, 1);
    sm8750wifi::qmiU8(w, 0x14, 1);
    sm8750wifi::qmiU32(w, 0x15, sm8750wifi::kWlfwClientId);
    constexpr uint8_t tags[] = {0x18, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x23, 0x25};
    for (auto tag : tags) sm8750wifi::qmiU8(w, tag, 1);
}

struct Host {
    // ICNSS2 main.c:130–131,994–1019,1218–1224,1349–1355,6655. Missing thermal or DDR observations stay absent.
    int ddr;
    uint32_t delay;
    Host(int ddrType, const int *milliC) : ddr(ddrType), delay(0) { sample(milliC); }

    // main.c:1218–1224,1349–1355,4816–4824. A later warm sample does not clear a cold delay.
    void sample(const int *milliC) {
        if (milliC && *milliC < 5000) delay = 500;
    }

    void capabilities(sm8750wifi::QmiWriter &w) const {
        // ICNSS2 qmi.c:3724–3757,3820–3910. The first exchange precedes calibration.
        using namespace sm8750wifi;
        qmiU32(w, 0x10, 1);
        qmiU8(w, 0x14, 1);
        qmiU8(w, 0x1a, 0);
        // Three *fixed* DDR ranges. The third stays empty.
        qmiTlvBegin(w, 0x1f);
        const uint64_t ranges[] = {iova, ipa - iova + ipaSize, msa, msaSize, 0, 0};
        for (auto x : ranges) qmiLe(w, x, 8);
        qmiTlvEnd(w);
        qmiU32(w, 0x20, 2);  // secondary build
        qmiU8(w, 0x21, 1);
        qmiTlvBegin(w, 0x22);
        qmiLe(w, 0, 2);  // chip ID
        qmiTlvEnd(w);
        qmiU8(w, 0x23, 0);
        qmiTlvBegin(w, 0x24);
        qmiLe(w, 32, 2);  // max peers
        qmiTlvEnd(w);
        qmiU8(w, 0x25, 1);
        // Three fixed chip records (id, count, two link IDs, two valid bits), one local link on chip zero.
        qmiTlvBegin(w, 0x26);
        constexpr uint8_t chips[3 * 6] = {0, 1, 0, 0, 1, 0};
        for (auto x : chips) qmiLe(w, x, 1);
        qmiTlvEnd(w);
        qmiU64(w, 0x27, kWlfwFeatureAuxUc);
        if (delay) qmiU32(w, 0x2b, delay);
        if (ddr > 0) qmiU32(w, 0x2c, uint32_t(ddr));
        // ICNSS2 main.c:1149–1162 and service header:140,358–366. BT and reset are absent in the WLAN node.
        constexpr uint32_t pins[] = {16, 0xffff, 95, 17, 18, 0xffff};
        qmiTlvBegin(w, 0x2d);
        qmiLe(w, sizeof pins / sizeof *pins, 1);
        for (auto pin : pins) qmiLe(w, pin, 4);
        qmiTlvEnd(w);
    }

    // ICNSS2 main.c:2118–2140,6755, qmi.c:1699–1710,3702–3706 and service header:188–196.
    enum Mode { Mission = sm8750wifi::kFirmwareModeNormal, Calibration = 7 };
    void mode(sm8750wifi::QmiWriter &w, Mode selected) const {
        sm8750wifi::qmiU32(w, 0x01, selected);
        sm8750wifi::qmiU8(w, 0x10, 0);
        if (delay) sm8750wifi::qmiU32(w, 0x12, delay);
    }
};

enum class File { Regdb, Board, Trace };

// ICNSS2 qmi.c:1326–1346,1594–1605. BDF/REGDB repeats the full size. QDSS carries the remaining size.
// The caller advances its segment number only after a successful response.
template <class Read>
inline void chunk(sm8750wifi::QmiWriter &w, File file, uint32_t id, uint32_t bytes, uint32_t segment, Read read) {
    using namespace sm8750wifi;
    if (!bytes || segment > (bytes - 1) / kWlfwMaxDataBytes) {
        w.overflow = true;
        return;
    }
    const uint32_t at = segment * kWlfwMaxDataBytes;
    const uint32_t left = bytes - at;
    const uint32_t n = left > kWlfwMaxDataBytes ? kWlfwMaxDataBytes : left;
    const auto fill = [&](uint8_t *to) { return read(at, to, n); };
    if (file == File::Trace) wlfwQdss(w, left, segment, n, fill);
    else wlfwBdf(w, id, bytes, segment, n, left == n, file == File::Board ? kBdfTypeElf : kBdfTypeRegdb, fill);
}

}  // namespace ivy::wlan
