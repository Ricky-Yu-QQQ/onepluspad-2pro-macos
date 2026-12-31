/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Exercise the CPU and domain picker with the idle-state data from alor.dtsi and sm8750.dtsi. */
#include <assert.h>
#include "sm8750_pm_policy.h"

#if defined(XNU_SOC_SM8845)
#define EXPECT_SS3 0x0200b354u
#else
#define EXPECT_SS3 0x0200c354u
#endif

static void
expect(const struct sm8750_pm_pick *p, int level)
{
	static const uint32_t params[] = { 0, 4, 0x01000054, EXPECT_SS3 };
	uint32_t param = UINT32_MAX;
	assert(sm8750_pm_pick_domain(p, &param) == level);
	assert(param == params[level]);
}

static void
check_cluster(const struct sm8750_pm_state *t, uint32_t cluster, uint32_t entry, uint32_t exit_us, uint32_t min_us)
{
	uint8_t disabled[SM8750_PM_LEVELS] = { 0 };
	const uint64_t residency[] = { 0, min_us, 9144, 10150 };
	struct sm8750_pm_pick p = {
		.table = t, .residency = residency, .disabled = disabled, .max = 3,
		.now = 100, .until = 100 + min_us, .latency_us = 4400,
		.cluster_mask = cluster, .all_mask = 255, .cluster_until = 10250, .all_until = 10250,
	};

	assert(t[1].entry_us == entry && t[1].exit_us == exit_us && t[1].residency_us == min_us);
	assert(t[2].entry_us == 2150 && t[2].exit_us == 1983 && t[2].residency_us == 9144);
	assert(t[3].entry_us == 2800 && t[3].exit_us == 4400 && t[3].residency_us == 10150);
	assert(sm8750_pm_pick_cpu(&p) == 1);
	p.until--;
	assert(sm8750_pm_pick_cpu(&p) == 0);
	p.until = 10250;
	for (p.idle = 0; p.idle <= 255; p.idle++) {
		expect(&p, p.idle == 255 ? 3 : (p.idle & cluster) == cluster ? 2 : 1);
	}
	p.idle = 255;
	p.max = 2;
	expect(&p, 2);
	p.max = 3;
	disabled[3] = 1;
	expect(&p, 2);
	disabled[3] = 0;
	disabled[2] = 1;
	expect(&p, 1);
	disabled[2] = 0;
	p.latency_us = 4399;
	expect(&p, 2);
	p.latency_us = 1982;
	expect(&p, 1);
	p.latency_us = 4400;
	p.all_until--;
	expect(&p, 2);
	p.cluster_until = p.all_until = 9243;
	expect(&p, 1);
}

int
main(void)
{
	check_cluster(sm8750_pm_states_e, 0x3f, 93, 129, 560);
	check_cluster(sm8750_pm_states_p, 0xc0, 172, 130, 686);
	return 0;
}
