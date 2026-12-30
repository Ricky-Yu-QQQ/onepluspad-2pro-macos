// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Snapshot.h"
#include <cassert>
#include <cstdio>
#include <string>

int main() {
    @autoreleasepool {
        mini::Telemetry r{};
        r.structSize = sizeof r;
        r.abiVersion = 1;
        r.cpuPerfMhz = 384;
        r.cpuPrimeMhz = 2304;
        r.flags = OPD_TELEM_FLAG_TSENS | OPD_TELEM_FLAG_GPU | OPD_TELEM_FLAG_DPU | OPD_TELEM_FLAG_BATTERY;
        for (auto &value : r.tsensDeciC) value = OPD_TSENS_INVALID_DECI_C;
        r.tsensDeciC[2] = 370;
        r.tsensDeciC[34] = 410;
        r.tsensValidCount = 2;
        r.gpuUp = r.gpuGxOn = r.gpuDcvsOn = r.dpuDirectLive = r.batValid = r.usbOnline = 1;
        r.gpuMhz = 403;
        r.gpuBusyPct = 44;
        r.dpuRefreshHz = 120;
        r.vbatMv = 4000;
        r.ibatMa = 3000;
        r.powerMw = r.ibusMa = 0;
        std::string status = "stage=2 woke=power key depth=3 deep=0 refused=1 cut=0/0";
        size_t bytes = sizeof r;
        int fail = 0;
        bool terminated = true;
        auto get = [&] {
            unsigned calls = 0;
            const auto out = mini::snapshot([&](const char *name, void *data, size_t *n, void *write, size_t len) {
                assert(!write && !len);
                if (++calls == 1) {
                    assert(strcmp(name, "kern.opd2515.telemetry") == 0 && *n == sizeof r);
                    memcpy(data, &r, sizeof r);
                    *n = bytes;
                    return fail & 1;
                }
                assert(strcmp(name, "kern.opd2515.sleep_status") == 0 && *n == 896);
                size_t claim = status.size() + terminated;
                if (claim <= *n) memcpy(data, status.c_str(), claim);
                *n = claim;
                return fail & 2;
            });
            assert(calls == 2);
            return out;
        };
        auto first = get();
        assert([first.metrics containsString:@"2304/384 MHz 37°C"]);
        assert([first.metrics containsString:@"403 MHz 44% 41°C"]);
        assert([first.metrics containsString:@"120 Hz"]);
        assert([first.metrics containsString:@"+12.0 W"]);
        assert([first.sleep isEqualToString:@(status.c_str())]);
        r.gpuDcvsOn = 0;
        for (auto utilization : {0, 44}) {
            r.gpuBusyPct = utilization;
            assert([get().metrics containsString:@"GPU 403 MHz — 41°C"]);
        }
        r.gpuDcvsOn = 1;
        r.gpuBusyPct = 0;
        assert([get().metrics containsString:@"GPU 403 MHz 0% 41°C"]);
        r.gpuBusyPct = 44;
        r.ibatMa = -1250;
        r.ibusMa = 800;
        r.gpuGxOn = 0;
        r.chgSusp = 1;
        auto second = get();
        assert([second.metrics containsString:@"-5.0 W"] && [second.metrics containsString:@"usbOnline=1 chgSusp=1"]);
        assert([second.metrics containsString:@"GX off"] && ![second.metrics containsString:@"44%"]);
        r.dpuRefreshHz = 30;
        r.tsensValidCount = 0;
        r.gpuGxOn = 1;
        r.gpuBusyPct = 255;
        r.batValid = 0;
        auto bad = get();
        assert([bad.metrics containsString:@"GPU 403 MHz — —"]);
        for (NSString *s in @[@"30 Hz", @"37°C", @"-5.0 W"]) assert(![bad.metrics containsString:s]);
        r.batValid = 1;
        r.flags = r.cpuPrimeMhz = r.cpuPerfMhz = 0;
        assert([get().metrics isEqualToString:@"CPU Prime/Perf —/— MHz —\nGPU — — —\nPanel —\nBattery —"]);

        for (fail = 0; fail < 4; ++fail) {
            auto s = get();
            assert(bool(s.metrics) == !(fail & 1) && bool(s.sleep) == !(fail & 2));
        }
        fail = 0;
        for (auto n : {size_t(0), sizeof r - 1, sizeof r + 1}) {
            bytes = n;
            assert(!get().metrics);
        }
        bytes = sizeof r;
        ++r.structSize;
        assert(!get().metrics);
        --r.structSize;
        ++r.abiVersion;
        assert(!get().metrics);
        --r.abiVersion;
        terminated = false;
        assert(!get().sleep);
        terminated = true;
        for (const char *s : {"", "stage=", "unknown", "stage=2\n", "stage=2\033"}) {
            status = s;
            assert(!get().sleep);
        }
        status = "stage=-4 (off)";
        status.resize(895, ' ');
        assert(get().sleep);
        status[10] = 0;
        assert(!get().sleep);
        status[10] = ' ';
        status += " ";
        assert(!get().sleep);
        std::puts("Mini snapshot ABI, partial reads, GX, TSENS, signed battery power and sleep text passed");
    }
}
