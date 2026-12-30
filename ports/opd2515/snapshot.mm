// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "Snapshot.h"
#include <cstdio>
#include <sys/sysctl.h>

int main(int argc, char **argv) {
    @autoreleasepool {
        if (argc != 2 || strcmp(argv[1], "--read") != 0) {
            std::fprintf(stderr, "Usage: mini-snapshot --read\n");
            return 2;
        }
        auto s = mini::snapshot(sysctlbyname);
        std::puts(s.metrics ? s.metrics.UTF8String : "Telemetry unavailable");
        std::puts(s.sleep ? s.sleep.UTF8String : "Sleep status unavailable");
        return s.metrics && s.sleep ? 0 : 1;
    }
}
