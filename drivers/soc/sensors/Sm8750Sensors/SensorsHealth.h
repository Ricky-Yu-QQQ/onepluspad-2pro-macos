/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026, Leo Zhang. All rights reserved. */
/* Sm8750Power's health report (Sm8750AdspContract.h, charging.md §9) as the guard's observation (SensorsGuard.h): the fatal
 * bit as it is now, and the crash reason only with it or while the DSP is down. A report of another contract version than the one
 * built against counts as a fatal sign (the fields may mean something else). Header only, plain C; host-tested (tests/erhai_board.c). */
#ifndef SENSORS_HEALTH_H
#define SENSORS_HEALTH_H
#include <Sm8750AdspContract.h>
#include "SensorsGuard.h"

static inline uint32_t sensors_power_state(const Sm8750AdspHealth *h)
{
#if defined(XNU_SOC_SM8845)
    return h->soccp_pmic;
#else
    return h->charger_pd;
#endif
}

/* Only release an RPC attachment to the same live DSP and power session. */
static inline int sensors_same_session(const Sm8750AdspHealth *h, uint32_t link, uint32_t power)
{
#if defined(XNU_SOC_SM8845)
    return sm8750_adsp_same_session(h, link, power);
#else
    return h->version == SM8750_ADSP_HEALTH_VERSION && h->dsp_up && !h->fatal &&
           sensors_power_state(h) == SG_CHARGER_UP && h->link_generation == link && h->charger_generation == power;
#endif
}

static inline SgDsp sensors_dsp_of(const Sm8750AdspHealth *h)
{
    SgDsp d;
    const int known = h->version == SM8750_ADSP_HEALTH_VERSION;
    d.dsp_up = known && h->dsp_up ? 1 : 0;
    d.fatal = !known || h->fatal ? 1 : 0;
    d.charger_state = sensors_power_state(h);
    d.charger_ups = h->charger_generation;
    d.link_generation = h->link_generation;
    /* SMEM crash text and fatal_reports are historical. A ready link with
     * the current fatal bit clear must not inherit the previous failure. */
    d.crash = (!d.dsp_up || d.fatal) && h->crash[0] ? h->crash : 0;
    return d;
}
#endif
