// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import "SystemMetrics.h"
#import "StatusFormat.h"
#include "Opd2515TelemetryProto.h"
#include "Opd2515DisplayProto.h"

namespace mini {
using Telemetry = Opd2515CoreTelemetryV1;
static_assert(OPD_TELEMETRY_ABI_VERSION == 1 && sizeof(Telemetry) == 296);

inline NSString *hardware(const Telemetry &r) {
    // ErhaiStatus orders clusters fastest first. Neither cluster reports a
    // limit here. Its GPU max/limit fields cannot carry instantaneous MHz.
    const ErhaiClusterInfo x{2, BOOL(r.cpuPrimeMhz != 0), double(r.cpuPrimeMhz), 0};
    const ErhaiClusterInfo p{6, BOOL(r.cpuPerfMhz != 0), double(r.cpuPerfMhz), 0};
    auto frequency = [](const ErhaiClusterInfo &c) {
        return c.freqValid ? ErhaiMHz(c.mhz) : @"—";
    };
    NSString *gpu = @"—", *util = @"—", *cpuTemp = @"—", *gpuTemp = @"—", *panel = @"—";
    if ((r.flags & OPD_TELEM_FLAG_GPU) && r.gpuUp) {
        if (!r.gpuGxOn) gpu = @"GX off";
        else {
            if (r.gpuMhz) gpu = [ErhaiMHz(r.gpuMhz) stringByAppendingString:@" MHz"];
            if (r.gpuDcvsOn && r.gpuBusyPct <= 100) util = ErhaiPercent(r.gpuBusyPct);
        }
    }
    if ((r.flags & OPD_TELEM_FLAG_TSENS) && r.tsensValidCount && r.tsensValidCount <= OPD_TSENS_SENSOR_COUNT) {
        Opd2515TsensZones zones{};
        opd_tsens_zone_summary(r.tsensDeciC, &zones);
        if (opd_tsens_is_valid(zones.cpuDeciC)) cpuTemp = ErhaiTemp(zones.cpuDeciC / 10.);
        if (opd_tsens_is_valid(zones.gpuDeciC)) gpuTemp = ErhaiTemp(zones.gpuDeciC / 10.);
    }
    if ((r.flags & OPD_TELEM_FLAG_DPU) && r.dpuDirectLive && opd2515_disp::findModeByHz(r.dpuRefreshHz))
        panel = [NSString stringWithFormat:@"%u Hz", unsigned(r.dpuRefreshHz)];

    // powerMw is discharge-only. USB online can coexist with battery
    // discharge. ABI 1 has neither pump currents nor the age of the readings.
    NSString *battery = @"—";
    if ((r.flags & OPD_TELEM_FLAG_BATTERY) && r.batValid && r.vbatMv > 0) {
        const double watts = double(r.vbatMv) * r.ibatMa / 1e6;
        battery = [NSString stringWithFormat:@"%@ (%d mV, %+d mA)  usbOnline=%u chgSusp=%u chgLimitPaused=%u",
                   ErhaiWattsPrecise(watts, YES), r.vbatMv, r.ibatMa, unsigned(r.usbOnline),
                   unsigned(r.chgSusp), unsigned(r.chgLimitPaused)];
    }
    return [NSString stringWithFormat:@"CPU Prime/Perf %@/%@ MHz %@\nGPU %@ %@ %@\nPanel %@\nBattery %@",
            frequency(x), frequency(p), cpuTemp, gpu, util, gpuTemp, panel, battery];
}

struct Snapshot {
    NSString *metrics = nil;
    NSString *sleep = nil;
};

// Two independent, read-only requests. A missing node must not hide the other.
template <class Read>
Snapshot snapshot(Read read) {
    Snapshot out{};
    Telemetry r{};
    size_t n = sizeof r;
    if (!read("kern.opd2515.telemetry", &r, &n, nullptr, 0) && n == sizeof r &&
        r.structSize == sizeof r && r.abiVersion == OPD_TELEMETRY_ABI_VERSION)
        out.metrics = hardware(r);

    char text[896] = {}; // Opd2515HwMon.cpp sysctlSleepStatus, includes final NUL
    n = sizeof text;
    if (!read("kern.opd2515.sleep_status", text, &n, nullptr, 0) && n >= 8 && n <= sizeof text &&
        text[n-1] == 0 && !strncmp(text, "stage=", 6)) {
        for (size_t i = 0; i < n-1; ++i) if (text[i] < ' ' || text[i] > '~') return out;
        out.sleep = [NSString stringWithUTF8String:text];
    }
    return out;
}
} // namespace mini
