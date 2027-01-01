/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* ADSP boot admission and health: when the DSP counts as idle or up,
 * and how the link generation moves. Portable C, host-tested in
 * tests/{smem_host.c,smp2p_host.c,ports_host.cpp}. */
#ifndef ADSP_HEALTH_H
#define ADSP_HEALTH_H
#include <stdint.h>
#include "QcomSmp2p.h"
#include "QcomSmem.h"
#ifdef __cplusplus
extern "C" {
#endif

#define ADSP_HEALTH_READY_STAGE 18      /* Sm8750AdspReady */
#define ADSP_SLAVE_FATAL 1u             /* slave-kernel bit 0 */
#define ADSP_SLAVE_READY 2u             /* slave-kernel bit 1 */

/* Item 443 may be empty before the first peer publication. A published
 * item needs a unique slave-kernel entry before we can decide it is idle. */
static inline int adsp_can_load(const QcomSmp2p *view, volatile int32_t *bits)
{
    if (qcom_smp2p_unpublished(view->in)) return 1;
    if (qcom_smp2p_check_in(view->in, view->local_pid, view->remote_pid)) return 0;
    const int index = qcom_smp2p_find_in(view, "slave-kernel");
    if (index < 0) return 0;
    const uint32_t value = qcom_smp2p_in_value(view, index);
    *bits = (int32_t)value;
    return !value;
}

/* alor.dtsi and sm8750.dtsi, smp2p-adsp. A missing input item is a cold
 * boot. An existing item of the wrong size or alignment is not. */
enum { AdspPid = 2, AdspPeerItem = 443, AdspMasterItem = 429 };

static inline int adsp_boot_input(const QcomSmem *mem, const QcomSmemPartition *part,
                                  QcomSmp2p *view, volatile int32_t *bits)
{
    view->local_pid = QCOM_SMEM_HOST_APPS;
    view->remote_pid = AdspPid;
    view->in = qcom_smem_words(mem, part, AdspPeerItem, QCOM_SMP2P_ITEM_BYTES);
    if (!view->in) {
        uint32_t off, size;
        return qcom_smem_find(mem, part, AdspPeerItem, &off, &size) == QcomSmemMissing ? 0 : QcomSmemCorrupt;
    }
    return adsp_can_load(view, bits) ? 0 : QcomSmemCorrupt;
}

/* Under the SMEM allocation lock, after the firmware wait. The lock
 * stabilizes the item layout. It does not freeze the remote processor. */
static inline int adsp_prepare_master(const QcomSmem *mem, const QcomSmemPartition *part,
                                      QcomSmp2p *ap, volatile int32_t *bits)
{
    QcomSmp2p view = {};
    int rc = adsp_boot_input(mem, part, &view, bits);
    if (rc) return rc;
    rc = qcom_smem_alloc(mem, part, AdspMasterItem, QCOM_SMP2P_ITEM_BYTES);
    if (rc && rc != QcomSmemExists) return rc;
    volatile uint32_t *out = qcom_smem_words(mem, part, AdspMasterItem, QCOM_SMP2P_ITEM_BYTES);
    if (!out || qcom_smp2p_init_out(ap, out, view.local_pid, view.remote_pid, view.in) ||
        qcom_smp2p_add_entry(ap, "master-kernel") != 0)
        return QcomSmemCorrupt;
    return 0;
}

/* Up: past the ready stage (not failed), ready and not fatal on SMP2P, GLINK agreed and not broken, the router's link has its hello. */
static inline int adsp_health_dsp_up(int32_t stage, uint32_t slave, int glink_ok, int router_up)
{
    return stage >= ADSP_HEALTH_READY_STAGE && (slave & ADSP_SLAVE_READY) && !(slave & ADSP_SLAVE_FATAL) && glink_ok && router_up;
}

/* A channel registration fits: a free slot, and two of the slots always left for Sm8750Power's own two channels (the router's and the
 * charger's), which may register after the clients' (registered: all so far; others: the clients' among them; own: this is one of
 * Sm8750Power's). */
static inline int adsp_channel_room(unsigned registered, unsigned others, int own, unsigned slots)
{
    return registered < slots && (own || others + 2 < slots);
}

/* The link generation: moves each time a channel that was up goes down, and when the transport breaks (once per break). */
typedef struct {
    uint32_t up_mask, generation;
    uint8_t broken;
} AdspLinkTrack;

static inline void adsp_link_channel(AdspLinkTrack *t, unsigned index, int up)
{
    const uint32_t bit = 1u << (index & 31);
    if (up) {t->up_mask |= bit; return;}
    if (t->up_mask & bit) {t->up_mask &= ~bit; t->generation++;}
}

static inline void adsp_link_broken(AdspLinkTrack *t, int broken)
{
    if (broken && !t->broken) t->generation++;
    t->broken = broken ? 1 : 0;
}

#ifdef __cplusplus
}
#endif
#endif
