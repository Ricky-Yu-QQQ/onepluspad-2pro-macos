// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "Handoff.h"

extern void enter_fd(struct handoff *) __attribute__((noreturn));
__attribute__((visibility("hidden"))) extern const diag_u8 payload[];
__attribute__((visibility("hidden"))) extern const diag_u8 _start[];
#ifdef CONSOLE_BASE
static struct handoff fixed = {
    .console = {.base = CONSOLE_BASE, .size = CONSOLE_SIZE},
    .magic = HANDOFF_MAGIC,
    .size = sizeof(struct handoff),
};
#else
static struct {
    diag_u8 console[CONSOLE_SIZE];
    struct ram_handoff entry;
} scratch __attribute__((aligned(4096)));
#endif

void diagnostic(diag_u64 armed_at, const void *fdt)
{
    // The arm64 Image size covers the shim, FD and any embedded payload.
    const diag_u64 image_bytes = *(const diag_u64 *)(_start + 16);
    const diag_u64 preamble = (diag_u64)(payload + FD_BYTES) - (diag_u64)_start;
#ifdef CONSOLE_BASE
    struct handoff *handoff = &fixed;
    handoff->panel_gpio = (const volatile diag_u32 *)PANEL_GPIO_CFG;
#else
    const diag_u64 base = (diag_u64)_start;
    const diag_u64 fd_end = (diag_u64)FD_BASE + FD_BYTES;
    if ((base & 0x1fffff) || image_bytes != preamble + APPENDED_BYTES || base + image_bytes < base ||
        (base < fd_end && base + image_bytes > FD_BASE) || !fdt ||
        ((diag_u64)fdt >= FD_BASE && (diag_u64)fdt < fd_end))
        system_reset();

    struct handoff *handoff = &scratch.entry.common;
    scratch.entry.image = _start;
    scratch.entry.image_bytes = image_bytes;
    handoff->console.base = (diag_u64)scratch.console;
    handoff->console.size = CONSOLE_SIZE;
    handoff->console.written = 0;
    handoff->panel_gpio = 0;
    handoff->magic = HANDOFF_MAGIC;
    handoff->size = sizeof(scratch.entry);
#endif
    handoff->console.armed_at = armed_at;
    handoff->fdt = fdt;
    handoff->bundle = image_bytes > preamble ? payload + FD_BYTES : 0;
    checkpoint(&handoff->console, "UEFI SHIM armed\n");
#ifdef CONSOLE_BASE
    panel_reset_checkpoint(handoff);
#endif
    checkpoint(&handoff->console, "FD enter\n");
    enter_fd(handoff);
}
