// SPDX-License-Identifier: BSD-2-Clause-Patent
// What drivers.py takes from board.toml [usb.gadget], for the host tests.
#pragma once
#if defined(XNU_SOC_SM8845)
#define ERHAI_USB_NAME "ivy"
#define ERHAI_USB_SERIAL "IVYDBG"
#define ERHAI_USB_MAC 0x02, 0x32, 0x35, 0x31, 0x35
#else
#define ERHAI_USB_NAME "erhai"
#define ERHAI_USB_SERIAL "ERHAIDBG"
#define ERHAI_USB_MAC 0x02, 0x50, 0x49, 0x41, 0x4e
#endif
