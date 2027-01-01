/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* PMIC arbiter bus 0. Exercise the actual discovery and mapping code without an SPMI device. */
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef uintptr_t vm_offset_t;
typedef size_t vm_size_t;
static size_t page;
#define trunc_page(x) ((x) & ~(page - 1u))
#define round_page(x) trunc_page((x) + page - 1u)
#define VM_WIMG_IO 1u
static vm_offset_t ml_io_map_unmappable(uint64_t, size_t, unsigned);
static void ml_io_unmap(vm_offset_t, size_t);
static vm_offset_t ml_io_map(uint64_t, size_t);
#define KERNEL 1
#include "qcom_spmi.h"

#if defined(XNU_SOC_SM8845)
enum { version = 8, last = 8190, stride = 0x200, shift = 0, map_off = 0x3000 };
#define OWNERS 0x0c42a000u
#define CHANNELS 0x0c900000u
#define OBSERVERS 0x0c4c0000u
#define INTR 0x0c8c0000u
#define IRQ (1u << 31)
_Static_assert(!QCOM_SPMI_SDAM, "unassigned SDAM");
#else
enum { version = 7, last = 1023, stride = 0x1000, shift = 8, map_off = 0x2000 };
#define OWNERS 0x0c42d000u
#define CHANNELS 0x0c500000u
#define OBSERVERS 0x0c440000u
#define INTR 0x0c4c0000u
#define IRQ (1u << 24)
_Static_assert(QCOM_SPMI_SDAM, "Erhai SDAM");
#endif

static _Alignas(16384) uint32_t core[0xc000 / 4], owners[0xc000 / 4];
static size_t maps[2], fail, owner_attempts;

static vm_offset_t
ml_io_map_unmappable(uint64_t pa, size_t size, unsigned flags)
{
	const unsigned i = pa != 0x0c400000;
	owner_attempts += i;
	assert(!maps[i] && flags == VM_WIMG_IO);
	assert(pa == (i ? OWNERS : 0x0c400000));
	assert(size == (i ? 0u : map_off) + (version == 7 ? 4096u : 32768u));
	if (fail == i + 1u) {
		return 0;
	}
	const size_t offset = pa % page;
	maps[i] = (size + offset + page - 1) / page * page;
	return (uintptr_t)(i ? owners : core) + offset;
}

static void
ml_io_unmap(vm_offset_t va, size_t bytes)
{
	const unsigned i = va != (uintptr_t)core;
	assert(va == (uintptr_t)(i ? owners : core) && bytes && bytes == maps[i]);
	maps[i] = 0;
}

static vm_offset_t
ml_io_map(uint64_t pa, size_t size)
{
	assert(size == stride);
	return pa;
}

static void
check_bus(void)
{
	assert(QCOM_SPMI_OBS == OBSERVERS && QCOM_SPMI_OBS_STRIDE == 32 && QCOM_SPMI_INTR == INTR);
	struct qcom_spmi_bus bus;
	uint32_t *entry = core + map_off / 4;
	uint32_t *ee = owners + (OWNERS % page) / 4;
	memset(core, 0, sizeof(core));
	memset(owners, 0, sizeof(owners));
	core[0] = (version == 7 ? 8u : 7u) << 28;
	core[1] = 1;
	assert(qcom_spmi_open(&bus) == -2 && !maps[0] && !maps[1]);
	core[0] = (uint32_t)version << 28;
	core[1] = 0;
	assert(qcom_spmi_open(&bus) == -2 && !maps[0] && !maps[1]);
	core[1] = ~0u;
	const size_t before = owner_attempts;
	assert(qcom_spmi_open(&bus) == -2 && !maps[0] && !maps[1]);
	assert(!bus.count && owner_attempts == before);
	if (version == 7) {
		assert(!qcom_spmi_count(core[0], 1025));
	}
	core[1] = (last + 1u) | (1u << 29);
	for (fail = 1; fail <= 2; fail++) {
		assert(qcom_spmi_open(&bus) == -1 && !maps[0] && !maps[1]);
	}
	fail = 0;
	assert(qcom_spmi_open(&bus) == 0 && bus.count == last + 1u);
	assert(qcom_spmi_apid(&bus, 0, QCOM_SPMI_READ) < 0);
	entry[0] = IRQ | (0x13u << shift);
	ee[0] = 3;
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_READ) == 0);
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_WRITE) < 0);
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_IRQ) < 0);
	entry[1] = 0x13u << shift;
	ee[1] = 8;
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_IRQ) == (version == 7 ? 1 : -1));
	entry[1] |= IRQ;
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_IRQ) == 1);
	entry[last] = entry[1];
	ee[last] = 1;
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_IRQ) == (version == 7 ? 1 : -1));
	ee[last] = 0;
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_IRQ) == (version == 7 ? 1 : last));
	assert(qcom_spmi_apid(&bus, 0x13, QCOM_SPMI_WRITE) == (version == 7 ? 1 : last));
	entry[last] = IRQ | (0x62u << shift);
	assert(qcom_spmi_apid(&bus, 0x62, QCOM_SPMI_IRQ) == last);
	if (version == 8) {
		entry[last] |= 0x1000;
		assert(qcom_spmi_apid(&bus, 0x62, QCOM_SPMI_READ) < 0);
		assert(qcom_spmi_apid(&bus, 0x1062, QCOM_SPMI_READ) == last);
	}
	assert((uintptr_t)qcom_spmi_writer(1) == CHANNELS + stride);
	assert((uintptr_t)qcom_spmi_writer(last) == CHANNELS + last * stride);
	assert(!qcom_spmi_writer(-1) && !qcom_spmi_writer(QCOM_SPMI_MAX_APIDS));
	qcom_spmi_close(&bus);
	assert(!maps[0] && !maps[1]);
}

int
main(void)
{
	for (page = 4096; page <= 16384; page *= 4) {
		check_bus();
	}
	return 0;
}
