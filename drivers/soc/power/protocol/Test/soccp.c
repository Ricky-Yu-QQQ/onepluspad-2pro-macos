/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "../BatteryBattmgr.h"
#include <assert.h>
#include <string.h>

/* Independent wire examples from the active oplus_hal_adsp scalar reads (project 25928). */
static const struct { int field; uint32_t opcode, property; int32_t value; } fields[] = {
    {PbmCapacity, 0x301, 68, 7031}, {PbmVoltage, 0x30, 7, 4050000}, {PbmCurrent, 0x30, 9, -523400},
    {PbmTemperature, 0x301, 67, 2650}, {PbmChargeCounter, 0x301, 69, 5624800},
    {PbmUsbOnline, 0x301, 6, 1}, {PbmUsbVoltage, 0x32, 1, 5012000}, {PbmUsbCurrent, 0x32, 3, 951000}
};

static void word(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i));
}

int main(void)
{
    PbmState b;
    pagani_bm_init(&b);
    b.layout = PbmLayoutSoccp;
    uint8_t packet[24], out[24];
    uint64_t mask = 0;
    for (unsigned pass = 0; pass < 2; ++pass) {
        pagani_bm_refresh(&b, pass);
        assert(b.slow_due == pass);
        for (unsigned i = 0; i < sizeof fields / sizeof fields[0]; ++i) {
            memset(packet, 0, sizeof packet);
            word(packet, 32778);
            word(packet + 4, 1);
            word(packet + 8, fields[i].opcode);
            word(packet + 16, fields[i].property);
            assert(pagani_bm_next(&b, out) == 24 && !memcmp(packet, out, 24));
            assert(!pagani_bm_next(&b, out) && pagani_bm_busy(&b));
            word(packet + 12, fields[i].property);
            word(packet + 16, (uint32_t)fields[i].value);
            assert(pagani_bm_receive(&b, packet, 23) == PbmIgnored);
            assert(pagani_bm_receive(&b, packet, 25) == PbmIgnored);
            for (unsigned at = 0; at <= 12; at += 4) {
                packet[at] ^= 1;
                assert(pagani_bm_receive(&b, packet, 24) == PbmIgnored && pagani_bm_busy(&b));
                packet[at] ^= 1;
            }
            if (pass && i == 2) {
                pagani_bm_timeout(&b);
                assert(!pagani_bm_has(&b, PbmCurrent) && !pagani_bm_busy(&b));
                mask &= ~pagani_bm_bit(PbmCurrent);
            } else {
                const int failed = pass && i == 4;
                if (failed) word(packet + 20, 1);
                assert(pagani_bm_receive(&b, packet, 24) == (i == 7 ? PbmCycleDone : PbmAnswer));
                if (failed) mask &= ~pagani_bm_bit(fields[i].field);
                else {
                    mask |= pagani_bm_bit(fields[i].field);
                    assert(b.value[fields[i].field] == fields[i].value);
                }
            }
            assert(b.valid == mask && pagani_bm_receive(&b, packet, 24) == PbmIgnored);
        }
        assert(!pagani_bm_next(&b, out) && b.layout == PbmLayoutSoccp && !b.layout_assumed);
    }
    for (unsigned property = 0; property <= 128; ++property) {
        assert(pagani_bm_set(&b, 0x31, property, 0, 0) == -2);
        assert(pagani_bm_set(&b, 0x33, property, 0, 0) == -2);
        assert(pagani_bm_set(&b, 0x300, property, 0, 0) == -2);
    }
    assert(!b.queued && !b.sets_sent && !b.enabled && !b.notifications);
    b.queued = 1;
    assert(!pagani_bm_next(&b, out));
    return 0;
}
