// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include "QcomQmp.h"
#include <Sm8750ScmLock.h>

// Adreno830Start.cpp owns the shared AOSS word. Take it before the first
// descriptor access and give it back after the answer or withdrawal.
// qcom_aoss.c waits HZ for each of link, remote channel, ack and send.
template <class WaitFree, class Wake, class WaitUntil>
int adspQmpMessage(QcomQmp &q, const char *message, volatile uint32_t *owner,
                   WaitFree waitFree, Wake wake, WaitUntil until)
{
    for (;;) {
        uint32_t expected = 0;
        if (__atomic_compare_exchange_n(owner, &expected, uint32_t(Sm8750ScmTagPower),
                                        false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) break;
        waitFree(owner);
    }
    int state = qcom_qmp_step(&q);
    while (state > 0 && state != QcomQmpOpen) {
        if (!until(1000, [&] { return qcom_qmp_step(&q) != state; })) {
            qcom_qmp_abandon(&q);
            state = -60;
            break;
        }
        state = q.state;
    }
    if (state == QcomQmpOpen) {
        state = qcom_qmp_send(&q, message);
        if (state == QcomQmpSending) {
            if (until(1000, [&] { return qcom_qmp_step(&q) == QcomQmpOpen; })) state = 0;
            else {
                qcom_qmp_abandon(&q);
                state = -60;
            }
        }
    }
    __atomic_store_n(owner, 0u, __ATOMIC_RELEASE);
    wake(owner);
    return state;
}
