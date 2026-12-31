// SPDX-License-Identifier: BSD-2-Clause-Patent
// One IPCC line feeds the DSP worker. The IRQ, deadline check and mask setup use the same routes.
#pragma once
#include <stdint.h>

namespace {
constexpr uint32_t kClientAop = 0, kClientLpass = 3, kSignalGlinkQmp = 0, kSignalSmp2p = 2;
constexpr uint32_t kEvSmp2p = 1, kEvGlink = 2, kEvAop = 4, kEvSend = 16;
constexpr uint32_t ipccId(uint32_t client, uint32_t signal) { return client << 16 | (signal & 0xffff); }

struct Doorbell {
    uint32_t id, event;
};

#if defined(XNU_SOC_SM8845)
constexpr uint32_t kClientSoccp = 13;
#endif
constexpr Doorbell kDoorbells[] = {
#if defined(XNU_SOC_SM8845)
    {ipccId(kClientSoccp, kSignalSmp2p), kEvSmp2p},
    {ipccId(kClientSoccp, kSignalGlinkQmp), kEvGlink},
#endif
    {ipccId(kClientLpass, kSignalSmp2p), kEvSmp2p},
    {ipccId(kClientLpass, kSignalGlinkQmp), kEvGlink},
    {ipccId(kClientAop, kSignalGlinkQmp), kEvAop},
};

constexpr uint32_t ipccEvent(uint32_t id)
{
    for (const auto &route : kDoorbells)
        if (id == route.id) return route.event;
    return 0;
}
}
