/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Test the whole decision to park or abort, including the unconditional disarm on return. */
#include <assert.h>
#include <string.h>
#include "sm8750_pm_policy.h"
#include "sm8750_pdc.h"
#include "sm8750_s2idle_policy.h"

#define KERN_SUCCESS 0
#define __builtin_arm_dsb(x) ((void)0)
#define SM8750_RTC_FEED_S 10u
enum { PON, RTC, ALARM };
static int sm8750_pon_apid = PON, sm8750_rtc_read_apid = RTC, sm8750_rtc_alarm_apid = ALARM;
static uint32_t pic[3][128], *sm8750_pon_chnl, *sm8750_rtc_alarm_chnl;
static uint32_t sm8750_sleep_timer_s, sm8750_rtc_final_s, sm8750_gpio_hall, *erhai_hall;
static bool sm8750_pdc_spmi_attached, sm8750_pdc_pon_armed, sm8750_pdc_rtc_armed;
static bool sm8750_pdc_hall_attached, sm8750_pdc_hall_armed, sm8750_pdc_kbd_armed, sm8750_pdc_ok = true;

static uint8_t regs[3][256];
static unsigned commands, fail_at, alarm_writes, rtc_reads, enable_attempts;
static bool watchdog, spi_refused, enabled;
static uint32_t pdc;
static bool sm8750_watchdog_enabled(void) { return watchdog; }
static void sm8750_pdc_kbd_arm(bool arm) { (void)arm; assert(false); }
static uint32_t sm8750_pdc_rd32(uint32_t reg) { assert(reg == 0x114); return pdc; }
static void sm8750_pdc_wr32(uint32_t reg, uint32_t value) { assert(reg == 0x114); pdc = value; }
static void sm8750_pdc_set_spi_level(uint32_t irq, bool high) { assert(irq == 778 && high); }

static int
armcpu_spi_set_enabled(uint32_t irq, bool on)
{
	assert(irq == 778);
	if (on) {
		enable_attempts++;
		if (spi_refused) {
			return -1;
		}
	}
	enabled = on;
	return KERN_SUCCESS;
}

static int
sm8750_spmi_read(int apid, uint8_t reg, uint8_t *value, unsigned n)
{
	assert(apid >= PON && apid <= ALARM && reg + n <= 256);
	rtc_reads += apid == RTC;
	if (++commands == fail_at) {
		return -1;
	}
	memcpy(value, &regs[apid][reg], n);
	return 0;
}

static int
sm8750_spmi_write(volatile uint32_t *ch, uint8_t reg, const uint8_t *value, unsigned n)
{
	assert(ch == pic[PON] || ch == pic[ALARM]);
	unsigned apid = ch == pic[PON] ? PON : ALARM;
	alarm_writes += apid == ALARM;
	if (++commands == fail_at) {
		return -1;
	}
	for (unsigned i = 0; i < n; i++) {
		switch (reg + i) {
		case SM8750_QPNPINT_EN_CLR:
			regs[apid][SM8750_QPNPINT_EN_SET] &= ~value[i];
			break;
		case SM8750_QPNPINT_EN_SET:
			regs[apid][SM8750_QPNPINT_EN_SET] |= value[i];
			break;
		default:
			regs[apid][reg + i] = value[i];
		}
	}
	return 0;
}

#include "wake_fixture.h"

static void
reset(uint32_t deadline, bool feed)
{
	memset(regs, 0, sizeof(regs));
	memset(pic, 0, sizeof(pic));
	regs[RTC][SM8750_RTC_EN_CTL] = SM8750_RTC_ENABLED;
	regs[RTC][SM8750_RTC_RDATA] = 100;
	regs[PON][SM8750_QPNPINT_POL_LOW] = 0xff;
	regs[PON][SM8750_QPNPINT_POL_HIGH] = 0x41;
	regs[PON][SM8750_QPNPINT_SET_TYPE] = 0x41;
	sm8750_pon_chnl = pic[PON];
	sm8750_rtc_alarm_chnl = pic[ALARM];
	sm8750_rtc_read_apid = RTC;
	sm8750_pdc_spmi_attached = true;
	spi_refused = enabled = false;
	commands = fail_at = alarm_writes = rtc_reads = enable_attempts = pdc = 0;
	sm8750_sleep_timer_s = deadline;
	watchdog = feed;
}

static unsigned
arm_and_disarm(bool success)
{
	const struct sm8750_pm_wake b = { .src = SM8750_SRC_POWER };
	assert(sm8750_pdc_arm_s2idle(&b) == success);
	const unsigned attempts = commands;
	assert(enabled == success);
	if (success) {
		assert(regs[PON][SM8750_QPNPINT_SET_TYPE] == 0xc1);
		assert(regs[PON][SM8750_QPNPINT_POL_HIGH] == 0xc1);
		assert(regs[PON][SM8750_QPNPINT_POL_LOW] == 0x7f);
		assert(regs[PON][SM8750_QPNPINT_EN_SET] & 0x80u);
		if (sm8750_sleep_timer_s || watchdog) {
			assert(sm8750_pdc_rtc_armed && (regs[ALARM][SM8750_QPNPINT_EN_SET] & 2u));
			assert(regs[ALARM][SM8750_RTC_ALARM_CTRL_OFF] & 0x80u);
			assert(regs[ALARM][SM8750_RTC_ALARM_RW_OFF] == (watchdog ? 110u : 160u));
		} else {
			assert(!sm8750_pdc_rtc_armed && !rtc_reads && !alarm_writes);
		}
	} else {
		assert(enable_attempts == (unsigned)spi_refused);
	}
	sm8750_pdc_disarm_s2idle();
	assert(!enabled && !(pdc & SM8750_PDC_IRQ_ENABLE));
	assert(!sm8750_pdc_pon_armed && !sm8750_pdc_rtc_armed);
	assert(!(regs[ALARM][SM8750_RTC_ALARM_CTRL_OFF] & 0x80u));
	assert(!(regs[ALARM][SM8750_QPNPINT_EN_SET] & 2u));
	assert(!(regs[PON][SM8750_QPNPINT_EN_SET] & 0x80u));
	return attempts;
}

int
main(void)
{
	reset(0, false);
	sm8750_pdc_spmi_attached = false;
	arm_and_disarm(false);
	reset(0, false);
	sm8750_pon_chnl = NULL;
	arm_and_disarm(false);
	reset(0, false);
	regs[PON][SM8750_QPNPINT_EN_SET] = 0x80;
	sm8750_rtc_alarm_chnl = NULL;
	arm_and_disarm(true);

	for (unsigned mode = 0; mode < 4; ++mode) {
		const uint32_t timeout = (mode & 1u) ? 60u : 0u;
		const bool feed = mode & 2u;
		reset(timeout, feed);
		const unsigned count = arm_and_disarm(true);
		for (unsigned i = 1; i <= count; i++) {
			reset(timeout, feed);
			fail_at = i;
			arm_and_disarm(false);
		}
		reset(timeout, feed);
		spi_refused = true;
		arm_and_disarm(false);
		if (!mode) {
			continue;
		}
		reset(timeout, feed);
		sm8750_rtc_alarm_chnl = NULL;
		arm_and_disarm(false);
		assert(!alarm_writes);
		reset(timeout, feed);
		sm8750_rtc_read_apid = -1;
		arm_and_disarm(false);
		assert(!alarm_writes);
		reset(timeout, feed);
		regs[RTC][SM8750_RTC_EN_CTL] = 0;
		arm_and_disarm(false);
		assert(!alarm_writes && rtc_reads == 1);
	}
	/* The watchdog's next feed uses the same alarm programming. Refuse every SPMI operation in turn. */
	reset(0, true);
	sm8750_rtc_final_s = 0;
	assert(sm8750_rtc_alarm_next(100));
	const unsigned count = commands;
	for (unsigned i = 1; i <= count; ++i) {
		reset(0, true);
		fail_at = i;
		assert(!sm8750_rtc_alarm_next(100));
		assert(!(regs[ALARM][SM8750_RTC_ALARM_CTRL_OFF] & 0x80u));
	}
	return 0;
}
