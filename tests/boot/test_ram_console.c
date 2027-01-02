// SPDX-License-Identifier: BSD-2-Clause-Patent
// Exercise SEC's admission logic on host memory without dereferencing a physical address.
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "Handoff.h"

#define STATIC static
#define CONST const
#define VOID void
#define FALSE 0
#define TRUE 1
#define MAX_UINT64 UINT64_MAX
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
typedef char CHAR8;
typedef int BOOLEAN;
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef uintptr_t UINTN;
enum { MAX_MEMORY_REGION_NAME_LENGTH = 32, MAX_ARM_MEMORY_REGION_DESCRIPTOR_COUNT = 128 };
enum { AddMem, NoHob, AddDev, HobOnlyNoCacheSetting, MEM_RES, SYS_MEM, UNCACHEABLE, SYS_MEM_CAP,
       Reserv, RtData, RtCode, MmIO, BsData, UNCACHED_UNBUFFERED_XN, WRITE_BACK_XN };
typedef struct {
    char Name[MAX_MEMORY_REGION_NAME_LENGTH];
    UINT64 Address, Length;
    UINT32 HobOption, ResourceType, ResourceAttribute, MemoryType, ArmAttributes;
} EFI_MEMORY_REGION_DESCRIPTOR;
static EFI_MEMORY_REGION_DESCRIPTOR mBaseMemoryDescriptor[] = {{.Name = "Kernel"}, {.Name = "PIL_Reserved"}};
static unsigned marks;
#define checkpoint(box, text) ((void)(box), (void)(text), ++marks)
#include "DiagnosticMemory.c.inc"

int main(void)
{
#ifdef ERHAI_INLINE_CONSOLE_SIZE
    const size_t align = 1 << 21;
    diag_u8 *image = aligned_alloc(align, align);
    assert(image);
    memset(image, 0, align);
    struct ram_handoff *ram = (void *)(image + 4096 + ERHAI_INLINE_CONSOLE_SIZE);
    struct handoff *h = &ram->common;
    struct boot_bundle *b = (void *)(ram + 1);
    b->kernel_bytes = 7;
    b->tree_bytes = 9;
    diag_u64 *trailer = (void *)(b->data + 16);
    size_t length = (diag_u8 *)(trailer + 2) - image;
    memcpy(image + 56, "ARM\x64", 4);
    memcpy(image + 16, &length, 8);
    ram->image = image;
    ram->image_bytes = length;
    h->magic = HANDOFF_MAGIC;
    h->size = sizeof(*ram);
    h->bundle = b;
    h->console.base = (UINTN)(image + 4096);
    h->console.size = ERHAI_INLINE_CONSOLE_SIZE;
    struct em_fd_plan plan = {.entry_count = 1};
    struct em_fd_entry *e = plan.entries;
    e->start = (UINTN)image;
    e->end = e->start + length;
    e->source = EM_FD_SPLIT_BOOT;
    assert(ValidateRamImage(h, &plan, e->end, e->end + 4096));
    assert(!ValidateRamImage(h, &plan, e->start, e->start + 4096));
    assert(!ValidateRamImage(h, &plan, e->end - 1, e->end));
#define REJECT(field, value) do { \
    __typeof__(field) saved = (field); \
    (field) = (value); \
    assert(!ValidateRamImage(h, &plan, 0, 4096)); \
    (field) = saved; \
} while (0)
    REJECT(e->source, EM_FD_SPLIT_HELD);
    REJECT(e->source, EM_FD_ABL_BOOT);
    REJECT(e->base_index, 1);
    REJECT(e->end, e->end - 1);
    REJECT(e->start, e->start + 4096);
    REJECT(h->size, sizeof(*h));
    REJECT(h->panel_gpio, (void *)image);
    REJECT(h->console.base, UINT64_MAX - 4095);
    REJECT(h->console.size, 4096);
    REJECT(ram->image, image + 1);
    REJECT(ram->image_bytes, UINT64_MAX);
    REJECT(image[56], 0);
    REJECT(h->bundle, (void *)(e->end - 8));
    REJECT(b->kernel_bytes, UINT32_MAX);
    REJECT(b->tree_bytes, 0);
    REJECT(b->trust_bytes, 4);
    REJECT(b->seed_bytes, 4);
    REJECT(trailer[0], EMBEDDED_MANAGER_MAGIC);
    REJECT(trailer[1], 12);
    assert(!BuildDynamicMemoryMap(h) && marks == 0);
    free(image);
#else
    struct handoff h = {0};
    assert(!BuildDynamicMemoryMap(&h) && marks == 2);
    assert(MapDiagnosticMailbox(0x10000000, 65536));
    assert(MapDiagnosticMailbox(0x10000000, 65536) && mRegionCount == 1);
    assert(!MapDiagnosticMailbox(0x10000000, 65537));
    gMemoryDescriptor[0].MemoryType = BsData;
    assert(!MapDiagnosticMailbox(0x10000000, 65536));
#endif
    return 0;
}
