// SPDX-License-Identifier: BSD-2-Clause-Patent
// WCN7750 WLFW 0x23 for replay. No power, MMIO or target enablement.
#pragma once
#include "IvyMemory.h"

namespace ivy::wlan {

namespace cfg {
using namespace sm8750wifi;

// OPPO ce_assignment.h:2085–2150. Target sizes differ from host rings, especially CE0/1/2/5.
// ce_main.c:1251–1299,1557–1589,5130–5140 counts the terminating zero service entry too.
template <bool Direct>
struct Tables {
    CePipeConfig target[9] = {
        {0, kCeDirOut, Direct ? 8u : 32u, 2048, 0},
        {1, kCeDirIn, 32, 2048, 0},
        {2, kCeDirIn, 32, 3520, 0},
        {3, kCeDirOut, 32, 3520, 0},
        {4, kCeDirOut, 256, 256, kCeFlagNoInterrupt},
        {5, kCeDirIn, Direct ? 16u : 0u, Direct ? 256u : 2048u, 0},
        {6, kCeDirInOut, 32, 16384, 0},
        {7, kCeDirIn, 32, 2048, 0},
        {8, kCeDirInOut, 32, 16384, 0},
    };
    CeServiceConfig routes[kCeServiceCount + (Direct ? 4 : 2)]{};

    constexpr Tables() {
        for (unsigned i = 0; i < kCeServiceCount; ++i) {
            auto &s = routes[i];
            s = kCeServices[i];
            if (s.service == kSvcCtrl && s.dir == kCeDirOut) s.pipe = controlPipe(Direct);
        }
        // htc_services.h:42,62,110. WMI diagnostics, then LPASS if advertised.
        routes[kCeServiceCount] = {0x107, kCeDirIn, 7};
        if constexpr (Direct) {
            routes[kCeServiceCount + 1] = {0x700, kCeDirOut, 0};
            routes[kCeServiceCount + 2] = {0x700, kCeDirIn, 5};
        }
    }
};
inline constexpr Tables<false> normal{};
inline constexpr Tables<true> direct{};

// This is a local replay contract. ICNSS2 qmi.c:3621–3623 truncates the actual host string.
// Require a C string here so recording and replay never silently discard a suffix.
inline bool validVersion(const char *s) {
    if (!s || !s[0]) return false;
    for (unsigned i = 0; s[i]; ++i)
        if (i == 16 || s[i] < ' ' || s[i] > '~') return false;
    return true;
}

// V3 shadow pointers are chip-relative offsets in HAL order. hal_wcn7750.c:2677–3106,
// hal_srng.c:288–356, ce_service_srng.c:1001–1019,1048–1074. Destination rings use TP.
// The published profile disables TCL command and status and has no generic extension.
inline void shadows(QmiWriter &w, const Memory &mem) {
    qmiTlvBegin(w, 0x17);
    const uint32_t countAt = w.length;
    qmiLe(w, 0, 1);
    auto add = [&](uint32_t addr) { qmiLe(w, addr, 4); };
    for (unsigned i = 0; i < 8; ++i) add(kDpReo2Sw1R2 + 8 * i + 4);
    add(kDpReo2Sw0R2 + 4);
    add(kUnitReo + 0x3028); // reinjection
    add(kUnitReo + 0x3020); // command
    add(kUnitReo + 0x30a8 + 4); // status
    for (unsigned i = 0; i < 5; ++i) add(kDpTcl1R2 + 8 * i);
    add(kDpIdleLinkR2);
    add(kDpSw2Wbm0R2);
    for (unsigned i = 0; i < 8; ++i) add(kDpWbm2Sw0R2 + kDpWbm2SwR2Stride * i + 4);
    for (unsigned i = 0; i < pipeCount; ++i) {
        const auto *ch = mem.channel(i);
        if (!ch) continue;
        add(ch->queue.r2); // CE_DST posts buffers and is a HAL source ring.
        if (ch->shape.receive) add(ch->status.r2 + 4);
    }
    if (!w.overflow) {
        const unsigned count = (w.length - countAt - 1) / 4;
        if (count > 38) w.overflow = true; // ICNSS2 qmi.c:74–76 reserves two of the forty.
        else w.buffer[countAt] = uint8_t(count);
    }
    qmiTlvEnd(w);
}
} // namespace cfg

// Separate buffers for the QMI writer, version and prepared memory. Reject invalid inputs at qmiEnd.
inline void configuration(sm8750wifi::QmiWriter &w, const Memory &mem, const char *version) {
    if (!mem.bytesUsed() || !cfg::validVersion(version)) {
        w.overflow = true;
        return;
    }
    if (mem.direct()) sm8750wifi::wlfwConfig(w, version, cfg::direct.target, cfg::direct.routes);
    else sm8750wifi::wlfwConfig(w, version, cfg::normal.target, cfg::normal.routes);
    cfg::shadows(w, mem);
}

} // namespace ivy::wlan
