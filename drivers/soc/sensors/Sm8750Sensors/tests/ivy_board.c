// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "check.h"
#include "../SensorsPolicy.h"

int main(void)
{
    CHECK(PS_CONTEXT_BANK == 5 && PS_PD_SENSORS == 2);
    CHECK(PS_STREAM_A == 0x1005 && PS_STREAM_A_MASK == 0x80);
    CHECK(PS_STREAM_B == 0x1045 && PS_STREAM_B_MASK == 0x20);
    CHECK(PS_SMMU_BASE == 0x15000000 && PS_SMMU_BYTES == 0x100000);
    CHECK(PS_CDSP_BASE == 0x9d700000 && PS_CDSP_BYTES == 0x1900000);
    CHECK(!strcmp(PS_ACCEL_AXES, "a+y+x+z"));
    CHECK(!strcmp(PS_TYPE_LIGHT, "ambient_light") && !PS_LIGHT_RGB);

    // A DSP address has no physical ownership. Exclude the former low
    // arena, every low page and both ends of the high LCP allocation.
    CHECK(!ps_iova_check(PS_ARENA_IOVA, PS_ARENA_BYTES, NULL));
    CHECK(ps_arena_check(PS_ARENA_IOVA, PS_ARENA_BYTES, NULL));
    CHECK(ps_arena_check(0x9d200000, PS_ARENA_BYTES, NULL));
    CHECK(ps_arena_check(0xfffff000, 8192, NULL));
    CHECK(ps_arena_check(0x87ffff000ull, 8192, NULL));
    CHECK(ps_arena_check(0x885fff000ull, 4096, NULL));
    CHECK(!ps_arena_check(0x886000000ull, PS_ARENA_BYTES, NULL));
    CHECK(ps_arena_check(0xffffff000ull, 8192, NULL));
    printf("PASS Ivy sensor profile: %u checks\n", checks);
    return 0;
}
