// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "AdspDoorbells.h"

static_assert(ipccEvent(0x30002) == kEvSmp2p);
static_assert(ipccEvent(0x30000) == kEvGlink);
static_assert(ipccEvent(0) == kEvAop);
static_assert(ipccEvent(0x2e0002) == 0);  // SM8750 polls SoCCP
static_assert(ipccEvent(0x110002) == 0);  // WPSS is not a DSP worker client
static_assert(ipccEvent(~0u) == 0);
#if defined(XNU_SOC_SM8845)
static_assert(ipccEvent(0xd0002) == kEvSmp2p);
static_assert(ipccEvent(0xd0000) == kEvGlink);
static_assert(sizeof kDoorbells / sizeof kDoorbells[0] == 5);
#else
static_assert(ipccEvent(0xd0002) == 0);
static_assert(ipccEvent(0xd0000) == 0);
static_assert(sizeof kDoorbells / sizeof kDoorbells[0] == 3);
#endif

int main() {}
