/* SPDX-License-Identifier: APSL-2.0 */
/* Independent expectations from OPPO bff9b447 drivers/soc/qcom/llcc-qcom.c:736-790,926-943. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "sm8750_pm_blockers.h"

static uint32_t any[0x2000 / 4], every[0x2000 / 4];

static void
test_probe(void)
{
	static const unsigned ids[] = { 1, 18, 31, 30, 32, 17 };
	static const unsigned kib[] = { 4608, 768, 512, 128, 0, 2048 };
	static const unsigned attr2[] = { 0x1000, 0x1100, 0x1100, 0x5100, 0x100, 0x1100 };
	static const unsigned controls[] = { 0x1000, 0x1008, 0x1010, 0x1018, 0x1020, 0x1028, 0x1030, 0x1038,
	                                    0x1040, 0x1080, 0x1088 };
	assert(SM8750_LLCC_BCAST_OR_PA == 0x34800000 && SM8750_LLCC_BCAST_AND_PA == 0x34c00000);
	assert(SM8750_LLCC_BANK0_PA == 0x31800000);
	assert(sizeof(sm8750_llcc_slices) / sizeof(sm8750_llcc_slices[0]) == sizeof(ids) / sizeof(ids[0]));
	for (unsigned i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
		const unsigned id = ids[i];
		assert(sm8750_llcc_slices[i].id == id);
		assert(id * 4096 + 8 <= SM8845_LLCC_STATUS_BYTES);
		for (unsigned fill = 0; fill <= 1; ++fill) {
			memset(any, fill ? 255 : 0, sizeof(any));
			sm8845_llcc_configure(any, i, 4);
			uint32_t *attr = any + 16 * id;
			assert(attr[0] == 0 && attr[2] == 0xffffff && attr[4] == attr2[i] && attr[5] == kib[i] * 4);
			memcpy(every, any, sizeof(any));
			const uint32_t own = 1u << (id % 32);
			assert(sm8845_llcc_controls_match(any, every, id, UINT32_MAX));
			for (unsigned j = 0; j < sizeof(controls) / sizeof(controls[0]); ++j) {
				const unsigned word = controls[j] / 4 + id / 32;
				every[word] ^= own;
				assert(!sm8845_llcc_controls_match(any, every, id, UINT32_MAX));
				assert(sm8845_llcc_controls_match(any, every, id, ~own));
				every[word] ^= own;
				every[word] ^= 1u << 7; /* unrelated slice in the same word */
				assert(!sm8845_llcc_controls_match(any, every, id, ~own));
				every[word] ^= 1u << 7;
				every[word ^ 1u] ^= own;
				assert(sm8845_llcc_controls_match(any, every, id, UINT32_MAX));
				every[word ^ 1u] ^= own;
				const bool set = controls[j] == 0x1018 || controls[j] == 0x1040 ||
				    (controls[j] == 0x1080 && (id == 1 || id == 17 || id == 32)) ||
				    (controls[j] == 0x1008 && (id == 1 || id == 17)) || (controls[j] == 0x1028 && id == 30);
				for (unsigned w = 0; w < 2; ++w) {
					uint32_t expected = fill ? UINT32_MAX : 0;
					if (w == id / 32 && set != fill) {
						expected ^= 1u << (id % 32);
					}
					assert(any[controls[j] / 4 + w] == expected);
				}
			}
		}
	}
}

static void
test_island(void)
{
	const uint32_t ver = 0x06000000u, four = 4u << 28;
	const uint32_t cap = 5889 * 1024 / 4 / 64, mask = 0x7fffff, mode = 0x7100;
	struct sm8750_llcc_plan p = sm8750_llcc_plan_island1(ver, four, 0, 0, 0, 0, 0);
	assert(p.status == SM8750_LLCC_PLAN_PROGRAM && p.attr0_want == 0 && p.attr1_want == mask);
	assert(p.attr2_want == mode && p.attr3_want == cap);
	assert(sm8750_llcc_plan_island1(ver, four, 0, 0, mask, mode, cap).status == SM8750_LLCC_PLAN_ALREADY_RESERVED);
	/* One bank active. The OR view sees it, while the AND view would report zero. */
	const uint32_t bank0 = 1, bank1 = 0;
	assert(sm8750_llcc_plan_island1(ver, four, bank0 | bank1, 0, mask, 0, cap).status == SM8750_LLCC_PLAN_ACTIVE);
	assert(sm8750_llcc_plan_island1(ver, four, 0, 0, mask, mode - 1, cap).status == SM8750_LLCC_PLAN_BAD_HW);
	assert(sm8750_llcc_plan_island1(ver, four, 0, 0, mask, mode, cap + 1).status == SM8750_LLCC_PLAN_BAD_HW);
	memset(any, 0, sizeof(any));
	uint32_t *attr = any + 12 * 16;
	attr[2] = mask;
	attr[4] = mode;
	attr[5] = cap;
	sm8845_llcc_set_flags(any, 12, SM8845_LLCC_COMMON);
	assert(any[0x1018 / 4] == (1u << 12) && any[0x1040 / 4] == (1u << 12));
	memcpy(every, any, sizeof(any));
	assert(!sm8845_llcc_island_ready(4, NULL, every));
	assert(!sm8845_llcc_island_ready(4, any, NULL));
	for (unsigned banks = 0; banks <= 15; ++banks) {
		assert(sm8845_llcc_island_ready(banks, any, every) == (banks == 4));
		if (banks != 4) {
			assert(sm8750_llcc_plan_island1(ver, banks << 28, 0, 0, mask, mode, cap).status == SM8750_LLCC_PLAN_BAD_BANKS);
		}
	}
	for (unsigned view = 0; view < 2; ++view) {
		uint32_t *trp = view ? any : every;
		const unsigned words[] = { 192, 194, 196, 197, 0x1040 / 4 };
		for (unsigned i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
			trp[words[i]] ^= 1u << 12;
			assert(!sm8845_llcc_island_ready(4, any, every));
			trp[words[i]] ^= 1u << 12;
		}
	}
	attr[0] = 0x7fffffff;
	attr[2] = 0;
	assert(!sm8845_llcc_island_ready(4, any, every));
}

int
main(void)
{
	test_probe();
	test_island();
	puts("Alor LLCC boot slices, bank views and SS3 readiness passed");
	return 0;
}
